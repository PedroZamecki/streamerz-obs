// SPDX-License-Identifier: GPL-3.0-or-later
#include "head.h"
#include "inference.h"
#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <thread>
#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#include <psapi.h>
#else
#include <sys/resource.h>
#endif

static double cpu_ms()
{
#ifdef _WIN32
    FILETIME create, end, system, user;
    GetProcessTimes(GetCurrentProcess(), &create, &end, &system, &user);
    auto ticks=[](FILETIME t) {return (uint64_t(t.dwHighDateTime)<<32) + t.dwLowDateTime;};
    return double(ticks(system)+ticks(user))*.0001;
#else
    return std::clock()*1000./CLOCKS_PER_SEC;
#endif
}
static double peak_mib()
{
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS p{};
    GetProcessMemoryInfo(GetCurrentProcess(), &p, sizeof(p));
    return p.PeakWorkingSetSize/1048576.;
#else
    rusage r{};
    getrusage(RUSAGE_SELF,&r);
    return r.ru_maxrss/1024.;
#endif
}
using namespace face;
using Clock = std::chrono::steady_clock;
static double ms(Clock::time_point start)
{
    return std::chrono::duration<double,std::milli>(Clock::now()-start).count();
}
static void paint(Frame &frame, const fixture::Head &head)
{
    auto pixels=head.pixels(width,height);
    std::memcpy(frame.rgba.data(), pixels.data(), frame.rgba.size());
}
int main(int argc, char **argv)
{
    bool gpu=argc>1 && !std::strcmp(argv[1],"--vulkan");
    auto start=Clock::now();
    auto tracker=gpu?vulkan_tracker():cpu_tracker();
    if (!tracker) {
        std::puts("Vulkan unavailable");
        return 77;
    }
    std::printf("%s startup %.2f ms\n",gpu?"Vulkan":"CPU",ms(start));
    Frame frame{};
    frame.faces=1;
    auto read=[&](){
        frame.time+=66666667;
        return tracker->read(frame)[0];
    };
    unsigned hits=0, false_positives=0;
    double mean=0;
    for (int i=0;i<8;++i) {
        fixture::Head head;
        head.light=i&1?.45f:1;
        head.dark=i&2;
        head.glasses=i&4;
        head.blur=i&2;
        head.tilt=i?-.25f+.075f*i:0;
        head.scale=i?.16f+.019f*i:.295f;
        frame.time+=1000000000;
        paint(frame,head);
        start=Clock::now();
        auto face=read();
        std::printf("variant %d acquisition %.2f ms",i,ms(start));
        if (face.serial) {
            auto truth=head.truth();
            double error=0;
            for (auto k:{33,263,1,61,291,13,14}) {
                auto d=face.points[k]-truth.points[k];
                error+=std::hypot(d.x*1280,d.y*720);
            }
            mean+=error/7;
            ++hits;
            std::printf(" mean %.2f px at 720p\n",error/7);
        } else
            std::puts(" missed");
        frame.rgba.fill(i*33);
        false_positives+=read().serial!=0;
        false_positives+=read().serial!=0;
    }
    std::printf("found %u/8, mean %.2f pixels, blank false positives %u/16\n",hits,mean/std::max(hits,1u),false_positives);
    paint(frame,fixture::Head{});
    if (!read().serial) {
        std::puts("Reacquisition failed");
        return 1;
    }
    constexpr unsigned n=90;
    start=Clock::now();
    auto cpu=cpu_ms();
    double jitter=0;
    Point previous{};
    for (unsigned i=0;i<n;++i) {
        auto f=read();
        if (!f.serial) {
            std::printf("Lost still face at %u\n",i);
            return 1;
        }
        auto d=f.points[1]-previous;
        previous=f.points[1];
        if (i)
            jitter+=std::hypot(d.x*1280,d.y*720);
    }
    double cost=(cpu_ms()-cpu)/n;
    std::printf("tracking %.3f ms, CPU %.3f ms, projected CPU at 15 Hz %.2f%% on %u threads, nose motion %.3f pixels/frame\n",
                ms(start)/n,cost,1.5*cost/std::max(1u,std::thread::hardware_concurrency()),std::thread::hardware_concurrency(),jitter/(n-1));
    double moving=0;
    unsigned followed=0;
    Motion motion;
    for (int i=0;i<45;++i) {
        fixture::Head head;
        head.cx+=.12f*std::sin(i*.1f);
        paint(frame,head);
        auto f=read();
        motion.update(f,frame.time);
        if (!f.serial || i<4)
            continue;
        auto estimate=motion.at(1,frame.time+33333333);
        head.cx=.5f+.12f*std::sin((i+.5f)*.1f);
        auto d=estimate-head.truth().points[1];
        moving+=std::hypot(d.x*1280,d.y*720);
        ++followed;
    }
    std::printf("Moving %u/41, predicted nose error %.2f pixels, peak RSS %.1f MiB\n",followed,moving/std::max(followed,1u),peak_mib());
    return followed>=38 && moving/followed<24 && hits>=6 && mean/hits<22 && !false_positives ? 0 : 1;
}
