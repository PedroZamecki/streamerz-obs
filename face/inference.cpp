// SPDX-License-Identifier: GPL-3.0-or-later
#include "inference.h"
#include "weights.h"
#include <net.h>
#include <stdexcept>
#if NCNN_VULKAN
#include <gpu.h>
#endif

namespace face {
namespace {
struct Crop {
    float x, y, side, angle;
    Point map(float u, float v) const
    {
        float c=std::cos(angle)*side, s=std::sin(angle)*side;
        return {x+c*u-s*v,y+s*u+c*v};
    }
};

// Letterbox the detector input. For tracking, sample the rotated square from
// the original thumbnail, keeping the two graphs' normalization separate.
ncnn::Mat input(const Frame &frame, Crop crop, int size, bool detector)
{
    ncnn::Mat result(size,size,3);
    float *planes[] = {result.channel(0),result.channel(1),result.channel(2)};
    float scale = detector ? 1/127.5f : 1/255.f;
    float offset = detector ? -1.f : 0.f;
    auto origin = crop.map(.5f/size-.5f,.5f/size-.5f);
    float dx=std::cos(crop.angle)*crop.side/size;
    float dy=std::sin(crop.angle)*crop.side/size;
    for (int y=0;y<size;++y) {
        float px = origin.x-y*dy-.5f, py = origin.y+y*dx-.5f;
        for (int x=0;x<size;++x,px+=dx,py+=dy) {
            int i=y*size+x;
            float fx=std::clamp(px,0.f,float(width-1)), fy=std::clamp(py,0.f,float(height-1));
            unsigned a=unsigned(fx), b=unsigned(fy);
            fx-=a;
            fy-=b;
            unsigned right=a+1<width?4:0, down=b+1<height?4*width:0;
            auto p=frame.rgba.data()+4*(b*width+a);
            for (unsigned k=0;k<3;++k,++p) {
                float top=p[0]+fx*(p[right]-p[0]);
                float bottom=p[down]+fx*(p[down+right]-p[down]);
                planes[k][i]=(top+fy*(bottom-top))*scale+offset;
            }
        }
    }
    return result;
}

struct Candidate {
    Crop crop{};
    float score = 0;
};

struct Model {
    ncnn::Net net;
    Model(bool gpu, const char *param, const uint32_t *weights, size_t bytes)
    {
        net.opt.num_threads=1;
        net.opt.use_vulkan_compute=gpu;
        if (net.load_param_mem(param) || net.load_model(reinterpret_cast<const unsigned char*>(weights))!=bytes)
            throw std::runtime_error("Invalid camera model");
    }
    ncnn::Extractor start(const ncnn::Mat &data)
    {
        auto run=net.create_extractor();
        if (run.input("v0",data))
            throw std::runtime_error("Invalid camera input");
        return run;
    }
};

ncnn::Mat output(ncnn::Extractor &run,const char *name)
{
    ncnn::Mat out;
    if (run.extract(name,out) || out.empty())
        throw std::runtime_error("Camera inference failed");
    return out;
}

class Landmarker final : public Tracker {
    Model detector, landmarks;
    std::array<Crop,limit> regions{};
    std::array<unsigned,limit> tracking{};
    unsigned serial=0;
    uint64_t last=0;

    void detect(const Frame &frame)
    {
        constexpr float edge=float(width);
        auto run=detector.start(input(frame,{width*.5f,height*.5f,edge,0},128,true));
        std::array<Candidate,896> candidates{};
        unsigned count=0;
        for (int grid : {16,8}) {
            auto scores=output(run,grid==16?"score16":"score8");
            auto boxes=output(run,grid==16?"box16":"box8");
            if (scores.w!=grid || scores.h!=grid || boxes.c!=16*scores.c)
                throw std::runtime_error("Invalid detector output");
            for (int a=0;a<scores.c;++a) {
                const float *channel=scores.channel(a);
                for (int i=0;i<grid*grid;++i) {
                    // Logit 0.4 is a probability just under 60 percent.
                    if (!(channel[i]>.4f))
                        continue;
                    auto at=[&](int k) {return boxes.channel(16*a+k)[i]*edge/128;};
                    float x=((i%grid+.5f)/grid-.5f)*edge+width*.5f+at(0);
                    float y=((i/grid+.5f)/grid-.5f)*edge+height*.5f+at(1);
                    float side=1.5f*std::max(at(2),at(3));
                    if (x<0 || x>=width || y<0 || y>=height || !(side>=12 && side<2*width))
                        continue;
                    float angle=std::atan2(at(7)-at(5),at(6)-at(4));
                    candidates[count++]={{x,y,side,angle},channel[i]};
                }
            }
        }
        std::sort(candidates.begin(),candidates.begin()+count,[](auto a, auto b){return a.score>b.score;});
        for (unsigned j=0;j<count;++j) {
            auto c=candidates[j].crop;
            bool overlap=false;
            unsigned slot=limit;
            for (unsigned i=0;i<frame.faces;++i) {
                if (!tracking[i]) {
                    slot=std::min(slot,i);
                    continue;
                }
                auto p=regions[i];
                float dx=p.x-c.x,dy=p.y-c.y,radius=.28f*(p.side+c.side);
                overlap |= dx*dx+dy*dy < radius*radius;
            }
            if (slot==limit)
                break;
            if (!overlap) {
                regions[slot]=c;
                tracking[slot]=++serial;
            }
        }
    }

    bool track(const Frame &frame, unsigned slot, Face &f)
    {
        auto crop=regions[slot];
        auto run=landmarks.start(input(frame,crop,256,false));
        auto presence=output(run,"presence");
        if (!(presence[0]>0))
            return false;
        auto points=output(run,"points");
        if (points.c!=1434)
            throw std::runtime_error("Invalid landmark output");
        float x0=width,x1=0,y0=height,y1=0;
        for (unsigned i=0;i<f.points.size();++i) {
            auto coord=[&](int k) {return points.channel(3*i+k)[0]/256.f;};
            auto p=crop.map(coord(0)-.5f,coord(1)-.5f);
            if (!std::isfinite(p.x+p.y+coord(2)))
                return false;
            x0=std::min(x0,p.x); x1=std::max(x1,p.x);
            y0=std::min(y0,p.y); y1=std::max(y1,p.y);
            f.points[i]={p.x/width,p.y/height,coord(2)*crop.side/width};
        }
        auto &p=f.points;
        auto axis=p[263]-p[33];
        float side=1.5f*std::max(x1-x0,y1-y0);
        if (!(side>=12 && side<2*width) || x1<0 || x0>=width || y1<0 || y0>=height)
            return false;
        regions[slot]={(x0+x1)*.5f,(y0+y1)*.5f,side,std::atan2(axis.y*height,axis.x*width)};
        auto dist=[&](int a,int b) {
            auto d=p[a]-p[b];
            return std::hypot(d.x*width,d.y*height);
        };
        float span=dist(33,263);
        if (span<3)
            return false;
        auto score=[](float v){return std::clamp(v,0.f,1.f);};
        // Four dimensionless measurements avoid running the separate
        // expression network on every crop.
        f.scores[Mouth]=score((dist(13,14)/span-.05f)*7);
        f.scores[Brows]=score(((dist(105,159)+dist(334,386))*.5f/span-.145f)*10);
        f.scores[Smile]=score((dist(61,291)/span-.49f)*6);
        f.scores[Blink]=score((.075f-(dist(159,145)+dist(386,374))*.5f/span)*22);
        f.serial=tracking[slot];
        return true;
    }

public:
    explicit Landmarker(bool gpu) :
        detector(gpu,face_detector_graph,face_detector_weights,sizeof(face_detector_weights)),
        landmarks(gpu,face_landmarks_detector_graph,face_landmarks_detector_weights,sizeof(face_landmarks_detector_weights)) {}
    Faces read(const Frame &frame) override
    {
        Faces result{};
        if (frame.time-last>500000000)
            tracking={};
        last=frame.time;
        for (unsigned i=frame.faces;i<limit;++i)
            tracking[i]=0;
        if (std::find(tracking.begin(),tracking.begin()+frame.faces,0)!=tracking.begin()+frame.faces)
            detect(frame);
        for (unsigned i=0;i<frame.faces;++i)
            if (tracking[i] && !track(frame,i,result[i]))
                tracking[i]=0;
        return result;
    }
};
} // namespace

std::unique_ptr<Tracker> cpu_tracker()
{
    return std::make_unique<Landmarker>(false);
}

std::unique_ptr<Tracker> vulkan_tracker()
{
#if NCNN_VULKAN
    if (ncnn::get_gpu_count()>0)
        return std::make_unique<Landmarker>(true);
#endif
    return {};
}
} // namespace face
