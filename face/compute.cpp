// SPDX-License-Identifier: GPL-3.0-or-later
#include "compute.h"
#include "compute-text.h"
#include "plan.h"
#include "people.h"
#include "weights.h"
#ifdef _WIN32
#include <d3dcompiler.h>
#include <dxgi.h>
#else
#include <EGL/egl.h>
#include <EGL/eglext.h>
#endif

namespace face
{
namespace
{
constexpr const char *kinds[] = {"IMAGE", "POINTS", "AROUND", "EACH", "LIGHT", "TOLD", "TURN", "NORM",
                                 "RICH",  "WIDE",   "MEAN",   "MASK"};
static_assert(std::size(kinds) == Programs);
bool software = false; // tests may use a card that isn't one
} // namespace

void allow_software_card() { software = true; }

std::shared_ptr<Card> Card::shared(Kind kind)
{
    static std::weak_ptr<Card> all[2];
    auto &current = all[kind];
    static std::mutex lock;
    std::lock_guard guard(lock);
    auto card = current.lock();
    if (!card || card->failed()) {
        card = std::make_shared<Card>(kind);
        current = card;
    }
    return card;
}

void Card::make() noexcept
{
    std::call_once(once, [&] {
        if (bad)
            return;
        try {
            auto p = std::make_unique<Plan>();
            unsigned kept = 0;
            if (kind == People)
                add_people(*p, people_tensors, people_jobs, people_weights);
            for (unsigned i = 0; kind == Faces && i < limit; ++i) {
                const unsigned at = i * Found::face;
                kept = 0;
                add(*p, face_landmarks_detector_graph, face_landmarks_detector_weights,
                    sizeof(face_landmarks_detector_weights), crop_size, wide_size + i * crop_size, 1, 0,
                    {{"points", at}, {"presence", at + Found::presence}}, Found::all, kept, !i);
                if (!i) {
                    Step light{};
                    light.out = Found::light;
                    light.row = wide_size;
                    light.outW = light.outH = light.outS = 1;
                    p->jobs.push_back({Light, light});
                }
                until[2 * i + 1] = p->jobs.size();
                add_expressions(*p, face_blendshapes_weights, sizeof(face_blendshapes_weights), told, expression_scale, at,
                                at + Found::scores, Found::all, kept, !i);
                until[2 * i + 2] = p->jobs.size();
            }
            if (kind == Faces)
                add(*p, face_detector_graph, face_detector_weights, sizeof(face_detector_weights), wide_size, 0, 2, -1,
                    {{"score16", Found::score16}, {"score8", Found::score8}, {"box16", Found::box16}, {"box8", Found::box8}},
                    Found::all, kept, true);
            until.back() = p->jobs.size();
            plan = std::move(p);
            build();
            // The card has its own copy now.
            plan->weights = {};
            made = true;
        } catch (...) {
            bad = true;
        }
    });
}

#ifdef _WIN32
namespace
{
template <class T> void drop(T *&what)
{
    if (what)
        what->Release();
    what = nullptr;
}
void check(HRESULT result)
{
    if (FAILED(result))
        throw std::runtime_error("the card said no");
}
} // namespace

Card::Card(Kind kind) : kind(kind)
{
    device = gs_get_device_type() == GS_DEVICE_DIRECT3D_11 ? static_cast<ID3D11Device *>(gs_get_device_obj()) : nullptr;
    if (device) {
        device->AddRef();
        device->GetImmediateContext(&context);
    }
    bad = !device || !able();
}

bool Card::able()
{
    if (device->GetFeatureLevel() < D3D_FEATURE_LEVEL_11_0 || device->GetCreationFlags() & D3D11_CREATE_DEVICE_SINGLETHREADED)
        return false;
    IDXGIDevice *dxgi = nullptr;
    IDXGIAdapter *adapter = nullptr;
    DXGI_ADAPTER_DESC desc{};
    if (SUCCEEDED(device->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void **>(&dxgi))) &&
        SUCCEEDED(dxgi->GetAdapter(&adapter)))
        adapter->GetDesc(&desc);
    drop(adapter);
    drop(dxgi);
    // Microsoft's own renderer runs on the processor: ncnn is faster there.
    return desc.VendorId && (software || desc.VendorId != 0x1414);
}

void Card::build()
{
    for (unsigned i = 0; i < Programs; ++i) {
        if (!plan->uses(i))
            continue;
        D3D_SHADER_MACRO with[] = {{"HLSL", "1"}, {kinds[i], "1"}, {nullptr, nullptr}};
        ID3DBlob *code = nullptr, *why = nullptr;
        auto result = D3DCompile(compute_text, sizeof(compute_text) - 1, nullptr, with, nullptr, "main", "cs_5_0",
                                 D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &why);
        if (FAILED(result) && why)
            blog(LOG_WARNING, "[streamerz-face] %s", static_cast<const char *>(why->GetBufferPointer()));
        drop(why);
        if (SUCCEEDED(result))
            result = device->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &programs[i]);
        drop(code);
        check(result);
    }
    auto buffer = [&](size_t bytes, unsigned stride, unsigned bind, const void *data) {
        D3D11_BUFFER_DESC desc{};
        desc.ByteWidth = unsigned(bytes);
        desc.Usage = data ? D3D11_USAGE_IMMUTABLE : D3D11_USAGE_DEFAULT;
        desc.BindFlags = bind;
        desc.MiscFlags = stride ? D3D11_RESOURCE_MISC_BUFFER_STRUCTURED : 0;
        desc.StructureByteStride = stride;
        D3D11_SUBRESOURCE_DATA from{data, 0, 0};
        ID3D11Buffer *made_one = nullptr;
        check(device->CreateBuffer(&desc, data ? &from : nullptr, &made_one));
        return made_one;
    };
    kept = buffer(plan->weights.size() * 2, 8, D3D11_BIND_SHADER_RESOURCE, plan->weights.data());
    room = buffer(size_t(plan->room) * 16, 16, D3D11_BIND_UNORDERED_ACCESS, nullptr);
    check(device->CreateShaderResourceView(kept, nullptr, &weights));
    check(device->CreateUnorderedAccessView(room, nullptr, &work));
    for (auto &job : plan->jobs)
        steps.push_back(buffer(sizeof(Step), 0, D3D11_BIND_CONSTANT_BUFFER, &job.step));
}

void Card::clear()
{
    for (auto &p : programs)
        drop(p);
    for (auto &s : steps)
        drop(s);
    steps.clear();
    drop(weights);
    drop(work);
    drop(kept);
    drop(room);
    drop(context);
    drop(device);
}

void Card::dispatch(size_t from, size_t to)
{
    unsigned last = Programs;
    for (size_t i = from; i < to; ++i) {
        auto &job = plan->jobs[i];
        if (last != job.program)
            context->CSSetShader(programs[last = job.program], nullptr, 0);
        context->CSSetConstantBuffers(0, 1, &steps[i]);
        const unsigned gy = job.program == Told || (job.program == Norm && !job.step.size) ? 1u : job.step.outS;
        context->Dispatch(job.step.groups(), gy, 1);
    }
}

bool Card::find(gs_texture_t *copy, Cutout &out)
{
    if (!ready())
        return false;
    ID3D11ShaderResourceView *picture = nullptr;
    auto texture = static_cast<ID3D11Texture2D *>(gs_texture_get_obj(copy));
    D3D11_SHADER_RESOURCE_VIEW_DESC seen{};
    seen.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    seen.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    seen.Texture2D.MipLevels = 1;
    if (!out.mask)
        out.mask = gs_texture_create(Cutout::w, Cutout::h, GS_R32F, 1, nullptr, 0);
    if (!out.own) {
        // OBS's textures can't be written by a compute shader, so this one is, and copied.
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = Cutout::w;
        desc.Height = Cutout::h;
        desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
        desc.Format = DXGI_FORMAT_R32_FLOAT;
        desc.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
        if (FAILED(device->CreateTexture2D(&desc, nullptr, &out.own)) ||
            FAILED(device->CreateUnorderedAccessView(out.own, nullptr, &out.view)))
            return false;
        const float none[4]{};
        context->ClearUnorderedAccessViewFloat(out.view, none);
    }
    if (!out.mask || FAILED(device->CreateShaderResourceView(texture, &seen, &picture)))
        return false;
    ID3D11RenderTargetView *target = nullptr;
    ID3D11DepthStencilView *depth = nullptr;
    context->OMGetRenderTargets(1, &target, &depth);
    context->OMSetRenderTargets(0, nullptr, nullptr);
    ID3D11ShaderResourceView *views[] = {weights, picture}, *none[] = {nullptr, nullptr};
    ID3D11UnorderedAccessView *rooms[] = {work, out.view}, *nowhere[] = {nullptr, nullptr};
    context->CSSetShaderResources(0, 2, views);
    context->CSSetUnorderedAccessViews(0, 2, rooms, nullptr);
    dispatch(0, plan->jobs.size());
    context->CSSetUnorderedAccessViews(0, 2, nowhere, nullptr);
    context->CSSetShaderResources(0, 2, none);
    context->CSSetShader(nullptr, nullptr, 0);
    context->CopyResource(static_cast<ID3D11Texture2D *>(gs_texture_get_obj(out.mask)), out.own);
    context->OMSetRenderTargets(1, &target, depth);
    drop(target);
    drop(depth);
    drop(picture);
    return true;
}

void Card::Cutout::lost()
{
    drop(view);
    drop(own);
}

bool Card::run(gs_texture_t *cuts, const Frame &about, Answer &answer)
{
    if (!ready())
        return false;
    auto texture = static_cast<ID3D11Texture2D *>(gs_texture_get_obj(cuts));
    if (answer.from != texture) {
        drop(answer.view);
        D3D11_SHADER_RESOURCE_VIEW_DESC desc{};
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        desc.Texture2D.MipLevels = 1;
        if (FAILED(device->CreateShaderResourceView(texture, &desc, &answer.view)))
            return false;
        answer.from = texture;
    }
    if (!answer.buffer) {
        D3D11_BUFFER_DESC desc{};
        desc.ByteWidth = Found::all * 16;
        desc.Usage = D3D11_USAGE_STAGING;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(device->CreateBuffer(&desc, nullptr, &answer.buffer)))
            return false;
    }
    // OBS draws only, so everything of the compute stage is ours. The cut-outs are let go for the next picture.
    ID3D11ShaderResourceView *views[] = {weights, answer.view}, *none[] = {nullptr, nullptr};
    ID3D11UnorderedAccessView *nowhere = nullptr;
    // OBS changes its target only when it draws again, and a texture still drawn to can't be read.
    ID3D11RenderTargetView *target = nullptr;
    ID3D11DepthStencilView *depth = nullptr;
    context->OMGetRenderTargets(1, &target, &depth);
    context->OMSetRenderTargets(0, nullptr, nullptr);
    context->CSSetShaderResources(0, 2, views);
    context->CSSetUnorderedAccessViews(0, 1, &work, nullptr);
    auto part = [&](unsigned which) { dispatch(until[which], until[which + 1]); };
    for (unsigned i = 0; i < about.faces; ++i)
        if (about.crops[i].side > 0) {
            part(2 * i);
            if (about.expressions)
                part(2 * i + 1);
        }
    if (about.wide.side > 0)
        part(2 * limit);
    context->CSSetUnorderedAccessViews(0, 1, &nowhere, nullptr);
    context->CSSetShaderResources(0, 2, none);
    context->CSSetShader(nullptr, nullptr, 0);
    context->OMSetRenderTargets(1, &target, depth);
    drop(target);
    drop(depth);
    auto copy = [&](unsigned from, unsigned to) {
        D3D11_BOX box{from * 16, 0, 0, to * 16, 1, 1};
        context->CopySubresourceRegion(answer.buffer, 0, from * 16, 0, 0, room, 0, &box);
    };
    Found::each(about, copy);
    if (about.wide.side > 0)
        copy(Found::wide, Found::all);
    return true;
}

const float *Card::map(Answer &answer)
{
    D3D11_MAPPED_SUBRESOURCE at{};
    return context && SUCCEEDED(context->Map(answer.buffer, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &at))
               ? static_cast<const float *>(at.pData)
               : nullptr;
}
void Card::unmap(Answer &answer) { context->Unmap(answer.buffer, 0); }

void Card::Answer::clear()
{
    drop(view);
    drop(buffer);
    from = nullptr;
}

Card::~Card() { clear(); }
#else
Card::Card(Kind kind) : kind(kind)
{
    display = eglGetCurrentDisplay();
    context = eglGetCurrentContext();
    bad = gs_get_device_type() != GS_DEVICE_OPENGL || !display || !context || !able();
}

bool Card::able()
{
    std::string name = reinterpret_cast<const char *>(glGetString(GL_RENDERER));
    // These run on the processor: ncnn is faster there.
    for (auto slow : {"llvmpipe", "softpipe", "SwiftShader"})
        if (name.find(slow) != std::string::npos && !software)
            return false;
    GLint count = 0, major = 0, minor = 0;
    glGetIntegerv(GL_MAJOR_VERSION, &major);
    glGetIntegerv(GL_MINOR_VERSION, &minor);
    if (major * 10 + minor >= 43)
        return true;
    // A context made as 3.3 may still have it all.
    glGetIntegerv(GL_NUM_EXTENSIONS, &count);
    unsigned found = 0;
    for (GLint i = 0; i < count; ++i) {
        std::string one = reinterpret_cast<const char *>(glGetStringi(GL_EXTENSIONS, GLuint(i)));
        found += one == "GL_ARB_compute_shader" || one == "GL_ARB_shader_storage_buffer_object";
    }
    return found == 2;
}

// Works in a context of its own that shares with OBS's, so that OBS goes on drawing meanwhile.
void Card::build()
{
    struct Own {
        EGLDisplay display;
        EGLContext context = EGL_NO_CONTEXT;
        ~Own()
        {
            eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
            if (context != EGL_NO_CONTEXT)
                eglDestroyContext(display, context);
            eglReleaseThread();
        }
    } own{display};
    EGLint id = 0, found = 0;
    EGLConfig config = EGL_NO_CONFIG_KHR;
    eglQueryContext(display, context, EGL_CONFIG_ID, &id);
    if (id) {
        const EGLint with[] = {EGL_CONFIG_ID, id, EGL_NONE};
        if (!eglChooseConfig(display, with, &config, 1, &found) || !found)
            throw std::runtime_error("no config");
    }
    const EGLint version[] = {EGL_CONTEXT_MAJOR_VERSION, 4, EGL_CONTEXT_MINOR_VERSION, 3,
                              EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE};
    if (!eglBindAPI(EGL_OPENGL_API) || !(own.context = eglCreateContext(display, config, context, version)) ||
        !eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, own.context))
        throw std::runtime_error("no context");
    for (unsigned i = 0; i < Programs; ++i) {
        if (!plan->uses(i))
            continue;
        const std::string head = std::string("#version 430\n#define ") + kinds[i] + "\n";
        const char *text[] = {head.c_str(), compute_text};
        auto shader = glCreateShader(GL_COMPUTE_SHADER);
        programs[i] = glCreateProgram();
        glShaderSource(shader, 2, text, nullptr);
        glCompileShader(shader);
        glAttachShader(programs[i], shader);
        glLinkProgram(programs[i]);
        GLint ok = 0;
        glGetProgramiv(programs[i], GL_LINK_STATUS, &ok);
        if (!ok) {
            char why[1024] = "";
            glGetShaderInfoLog(shader, sizeof(why), nullptr, why);
            blog(LOG_WARNING, "[streamerz-face] %s", why);
        }
        glDeleteShader(shader);
        if (!ok)
            throw std::runtime_error("no program");
    }
    auto buffer = [](unsigned &name, size_t bytes, const void *data, GLenum use) {
        glGenBuffers(1, &name);
        glBindBuffer(GL_COPY_WRITE_BUFFER, name);
        glBufferData(GL_COPY_WRITE_BUFFER, GLsizeiptr(bytes), data, use);
    };
    GLint align = 256;
    glGetIntegerv(GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT, &align);
    stride = (sizeof(Step) + size_t(align) - 1) / size_t(align) * size_t(align);
    std::vector<uint8_t> all(stride * plan->jobs.size());
    for (size_t i = 0; i < plan->jobs.size(); ++i)
        std::memcpy(all.data() + i * stride, &plan->jobs[i].step, sizeof(Step));
    buffer(kept, plan->weights.size() * 2, plan->weights.data(), GL_STATIC_DRAW);
    buffer(room, size_t(plan->room) * 16, nullptr, GL_DYNAMIC_COPY);
    buffer(steps, all.size(), all.data(), GL_STATIC_DRAW);
    if (glGetError())
        throw std::runtime_error("no room");
    // Only what is finished may be used from the other context.
    glFinish();
}

void Card::clear()
{
    for (auto &p : programs) {
        glDeleteProgram(p);
        p = 0;
    }
    for (auto b : {&kept, &room, &steps}) {
        glDeleteBuffers(1, b);
        *b = 0;
    }
}

namespace
{
// OBS remembers its program and textures, so both go back to what they were. It uses no such buffers.
struct Aside {
    GLint program = 0, unit = 0;
    Aside(gs_texture_t *picture, unsigned kept, unsigned room)
    {
        glGetIntegerv(GL_CURRENT_PROGRAM, &program);
        glGetIntegerv(GL_ACTIVE_TEXTURE, &unit);
        glActiveTexture(GL_TEXTURE15);
        glBindTexture(GL_TEXTURE_2D, *static_cast<GLuint *>(gs_texture_get_obj(picture)));
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, kept);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, room);
    }
    ~Aside()
    {
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, 0);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, 0);
        glBindBufferBase(GL_UNIFORM_BUFFER, 0, 0);
        glBindTexture(GL_TEXTURE_2D, 0);
        glActiveTexture(GLenum(unit));
        glUseProgram(GLuint(program));
    }
};
} // namespace

void Card::dispatch(size_t from, size_t to)
{
    unsigned last = Programs;
    for (size_t i = from; i < to; ++i) {
        auto &job = plan->jobs[i];
        if (last != job.program)
            glUseProgram(programs[last = job.program]);
        glBindBufferRange(GL_UNIFORM_BUFFER, 0, steps, GLintptr(i * stride), sizeof(Step));
        const unsigned gy = job.program == Told || (job.program == Norm && !job.step.size) ? 1u : job.step.outS;
        glDispatchCompute(job.step.groups(), gy, 1);
        glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);
    }
}

bool Card::find(gs_texture_t *copy, Cutout &out)
{
    if (!ready())
        return false;
    if (!out.mask) {
        const std::vector<float> none(size_t(Cutout::w) * Cutout::h);
        auto from = reinterpret_cast<const uint8_t *>(none.data());
        out.mask = gs_texture_create(Cutout::w, Cutout::h, GS_R32F, 1, &from, 0);
        if (!out.mask)
            return false;
    }
    Aside aside(copy, kept, room);
    glBindImageTexture(0, *static_cast<GLuint *>(gs_texture_get_obj(out.mask)), 0, GL_FALSE, 0, GL_READ_WRITE, GL_R32F);
    dispatch(0, plan->jobs.size());
    glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT);
    glBindImageTexture(0, 0, 0, GL_FALSE, 0, GL_READ_ONLY, GL_R32F);
    return true;
}

void Card::Cutout::lost() {}

bool Card::run(gs_texture_t *cuts, const Frame &about, Answer &answer)
{
    if (!ready())
        return false;
    Aside aside(cuts, kept, room);
    auto part = [&](unsigned which) { dispatch(until[which], until[which + 1]); };
    for (unsigned i = 0; i < about.faces; ++i)
        if (about.crops[i].side > 0) {
            part(2 * i);
            if (about.expressions)
                part(2 * i + 1);
        }
    if (about.wide.side > 0)
        part(2 * limit);
    glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
    glBindBuffer(GL_COPY_READ_BUFFER, room);
    if (!answer.buffer) {
        glGenBuffers(1, &answer.buffer);
        glBindBuffer(GL_COPY_WRITE_BUFFER, answer.buffer);
        glBufferData(GL_COPY_WRITE_BUFFER, Found::all * 16, nullptr, GL_STREAM_READ);
    }
    glBindBuffer(GL_COPY_WRITE_BUFFER, answer.buffer);
    auto copy = [](unsigned from, unsigned to) {
        glCopyBufferSubData(GL_COPY_READ_BUFFER, GL_COPY_WRITE_BUFFER, from * 16, from * 16, (to - from) * 16);
    };
    Found::each(about, copy);
    if (about.wide.side > 0)
        copy(Found::wide, Found::all);
    glBindBuffer(GL_COPY_READ_BUFFER, 0);
    glBindBuffer(GL_COPY_WRITE_BUFFER, 0);
    return true;
}

const float *Card::map(Answer &answer)
{
    glBindBuffer(GL_COPY_READ_BUFFER, answer.buffer);
    auto at = glMapBufferRange(GL_COPY_READ_BUFFER, 0, Found::all * 16, GL_MAP_READ_BIT);
    if (!at)
        glBindBuffer(GL_COPY_READ_BUFFER, 0);
    return static_cast<const float *>(at);
}
void Card::unmap(Answer &)
{
    glUnmapBuffer(GL_COPY_READ_BUFFER);
    glBindBuffer(GL_COPY_READ_BUFFER, 0);
}

void Card::Answer::clear()
{
    if (buffer)
        glDeleteBuffers(1, &buffer);
    buffer = 0;
}

Card::~Card()
{
    obs_enter_graphics();
    clear();
    obs_leave_graphics();
}
#endif

void Card::Cutout::clear()
{
    lost();
    gs_texture_destroy(mask);
    mask = nullptr;
}

void Card::lost()
{
    bad = true;
#ifdef _WIN32
    // While it's still being made, the tracker's thread has it: then it goes with the last camera.
    if (made)
        clear();
#endif
}
} // namespace face
