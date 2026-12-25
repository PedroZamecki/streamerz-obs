// SPDX-License-Identifier: GPL-2.0-or-later
// A film that goes round, for what moves in an overlay but never reacts. Its pictures are kept the way
// graphics cards read them, so playing one is handing over the next: nothing is decoded and nothing comes back
// from the card, which is what a video costs here. A picture is stored as what changed since the one before.
//
// The file (docs/PROTOCOL.md, "Films") is read by OBS's own thread for letting go of sources, a picture at a
// time. That thread also destroys them, after everything queued before: a film is never read once it is gone.
// The graphics thread only looks whether the next picture is there, and shows the one it has until then.
#include "streamerz.h"
#include <graphics/graphics.h>
#include <util/platform.h>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>
#ifdef _WIN32
#include <d3d11.h>
#endif

namespace {
constexpr char MAGIC[8] = {'S', 'Z', 'F', 'I', 'L', 'M', '1', 0};
constexpr uint32_t MAX_SIDE = 8192, MAX_FRAMES = 36'000, MAX_RATE = 240;
constexpr float FIRST_WAIT = 2, LONGEST_WAIT = 60;

struct Header {
    char magic[8];
    uint32_t width, height, rate, frames, planes, reserved;
};
static_assert(sizeof(Header) == 32);

// Blocks of 4 by 4: 16 bytes for the colours, and 8 for how much it covers, in the front half of another 16.
struct Plane {
    size_t size;
    std::vector<uint8_t> blocks;
    // The first and last block that changed since the picture shown, and one past it.
    size_t from, to;
};

// The next picture: Due is one whose time has come.
enum class Next { Failed, Reading, Ready, Due };

struct Film {
    obs_source_t *source = nullptr;

    std::mutex lock;
    std::string path;
    std::atomic<uint32_t> asked{0};

    // Whoever made it Reading has the part below, and then the reader. The graphics thread looks at it otherwise.
    std::atomic<Next> next{Next::Failed};
    FILE *file = nullptr;
    Header header{};
    uint32_t opened = 0, frame = 0;
    int64_t second = 0;
    std::vector<Plane> planes;

    // The graphics thread's.
    gs_texture_t *textures[2] = {};
    float since = 0, wait = 0, pause = FIRST_WAIT;
    std::atomic<uint32_t> width{0}, height{0};
    // Of the picture in the textures: another file's size is known before its first picture is drawn.
    uint32_t shown_width = 0, shown_height = 0;
};

// With this module's own C runtime: on Windows it isn't OBS's, whose files are no use here.
FILE *open_file(const std::string &path)
{
#ifdef _WIN32
    wchar_t *wide = nullptr;
    os_utf8_to_wcs_ptr(path.c_str(), 0, &wide);
    FILE *file = nullptr;
    if (wide && _wfopen_s(&file, wide, L"rb"))
        file = nullptr;
    bfree(wide);
    return file;
#else
    return fopen(path.c_str(), "rbe");
#endif
}

int64_t place(FILE *file)
{
#ifdef _WIN32
    return _ftelli64(file);
#else
    return ftello(file);
#endif
}

bool go_to(FILE *file, int64_t to)
{
#ifdef _WIN32
    return !_fseeki64(file, to, SEEK_SET);
#else
    return !fseeko(file, to, SEEK_SET);
#endif
}

template<typename T> bool take(FILE *file, T *to, size_t count = 1)
{
    return fread(to, sizeof(T), count, file) == count;
}

// What changed in one picture. Every number is checked: the file may be cut short or not a film at all.
bool take_picture(Film &film)
{
    for (auto &plane : film.planes) {
        const size_t blocks = plane.blocks.size() / 16;
        uint32_t runs;
        if (!take(film.file, &runs) || runs > blocks)
            return false;
        for (size_t at = 0; runs--;) {
            uint32_t run[2];
            if (!take(film.file, run, 2) || run[0] > blocks - at || run[1] > blocks - at - run[0])
                return false;
            at += run[0];
            if (!run[1])
                continue;
            // The short ones are read behind where they go, then spread from the front.
            uint8_t *to = &plane.blocks[at * 16], *read = to + run[1] * (16 - plane.size);
            if (!take(film.file, read, run[1] * plane.size))
                return false;
            for (uint32_t i = 0; plane.size < 16 && i < run[1]; i++) {
                memcpy(to + i * 16, read + i * 8, 8);
                memset(to + i * 16 + 8, 0, 8);
            }
            plane.from = std::min(plane.from, at);
            at += run[1];
            plane.to = std::max(plane.to, at);
        }
    }
    return true;
}

void shut(Film &film)
{
    if (film.file)
        fclose(film.file);
    film.file = nullptr;
}

bool open_film(Film &film, const std::string &path)
{
    shut(film);
    film.file = path.empty() ? nullptr : open_file(path);
    Header h;
    if (!film.file || !take(film.file, &h) || memcmp(h.magic, MAGIC, sizeof(MAGIC)) || !h.width || !h.height ||
        h.width > MAX_SIDE || h.height > MAX_SIDE || !h.rate || h.rate > MAX_RATE || !h.frames ||
        h.frames > MAX_FRAMES || !h.planes || h.planes > 2)
        return false;
    film.header = h;
    const size_t blocks = size_t{(h.width + 3) / 4} * ((h.height + 3) / 4);
    film.planes.clear();
    for (uint32_t i = 0; i < h.planes; i++)
        film.planes.push_back({i ? size_t{8} : size_t{16}, std::vector<uint8_t>(blocks * 16), 0, blocks});
    film.frame = 0;
    if (!take_picture(film))
        return false;
    film.second = place(film.file);
    return true;
}

bool advance(Film &film)
{
    // After the last picture comes what turns it into the first.
    if (!take_picture(film))
        return false;
    if (++film.frame < film.header.frames)
        return true;
    film.frame = 0;
    return go_to(film.file, film.second);
}

void read_next(void *param)
{
    auto &film = *static_cast<Film *>(param);
    const uint32_t asked = film.asked;
    bool ok;
    if (film.file && film.opened == asked) {
        ok = advance(film);
    } else {
        std::string path;
        {
            const std::lock_guard held(film.lock);
            path = film.path;
        }
        ok = open_film(film, path);
        if (!ok && !path.empty() && film.opened != asked)
            blog(LOG_WARNING, "Streamerz film can't be read: %s", path.c_str());
        film.opened = asked;
    }
    if (!ok)
        shut(film);
    film.next = ok ? Next::Ready : Next::Failed;
}

// Which rows of blocks to send, and the size of the picture in blocks.
struct Rows {
    uint32_t top, count, across, down;
    const uint8_t *from(const Plane &plane) const { return &plane.blocks[size_t{top} * across * 16]; }
};

// Asks Direct3D itself. libobs takes a row of these formats to be a quarter as long as it is, so what it makes a
// texture with comes out wrong below the first row. False where OBS draws with OpenGL.
bool send_direct(gs_texture_t *&texture, const Plane &plane, const Rows &rows)
{
#ifdef _WIN32
    if (gs_get_device_type() != GS_DEVICE_DIRECT3D_11)
        return false;
    if (!texture || gs_texture_get_width(texture) != rows.across * 4 || gs_texture_get_height(texture) != rows.down * 4) {
        gs_texture_destroy(texture);
        texture = gs_texture_create(rows.across * 4, rows.down * 4, GS_DXT5, 1, nullptr, 0);
    }
    if (!texture)
        return true;
    ID3D11DeviceContext *context = nullptr;
    static_cast<ID3D11Device *>(gs_get_device_obj())->GetImmediateContext(&context);
    const D3D11_BOX place{0, rows.top * 4, 0, rows.across * 4, (rows.top + rows.count) * 4, 1};
    context->UpdateSubresource(static_cast<ID3D11Texture2D *>(gs_texture_get_obj(texture)), 0, &place,
                               rows.from(plane), rows.across * 16, 0);
    context->Release();
    return true;
#else
    return false;
#endif
}

// Inside the graphics context. Only the rows that changed go to the card. Each round begins with a whole picture: a
// card that was reset has it right again.
void show(Film &film)
{
    const uint32_t across = (film.header.width + 3) / 4, down = (film.header.height + 3) / 4;
    for (size_t i = 0; i < 2; i++) {
        gs_texture_t *&texture = film.textures[i];
        if (i >= film.planes.size()) {
            gs_texture_destroy(std::exchange(texture, nullptr));
            continue;
        }
        Plane &plane = film.planes[i];
        const size_t from = std::exchange(plane.from, SIZE_MAX), to = std::exchange(plane.to, 0);
        if (from >= to)
            continue;
        const auto top = static_cast<uint32_t>(from / across), end = static_cast<uint32_t>((to - 1) / across) + 1;
        const Rows whole{0, down, across, down}, changed{top, end - top, across, down};
        const Rows &rows = texture && film.frame ? changed : whole;
        if (send_direct(texture, plane, rows))
            continue;
        // OpenGL gets them through another texture, unless they are most of the picture.
        const bool part = rows.count <= down / 2;
        const uint8_t *blocks = part ? rows.from(plane) : plane.blocks.data();
        gs_texture_t *made = gs_texture_create(across * 4, (part ? rows.count : down) * 4, GS_DXT5, 1, &blocks, 0);
        if (part)
            gs_copy_texture_region(texture, 0, rows.top * 4, made, 0, 0, across * 4, rows.count * 4);
        else
            std::swap(texture, made);
        gs_texture_destroy(made);
    }
}

bool claim(Film &film, Next from)
{
    return film.next.compare_exchange_strong(from, Next::Reading);
}

void go_on(Film &film)
{
    obs_queue_task(OBS_TASK_DESTROY, read_next, &film, false);
}

// Once for each of OBS's pictures.
void tick(void *data, float seconds)
{
    auto &film = *static_cast<Film *>(data);
    const Next next = film.next;
    if (next == Next::Reading)
        return;
    // Another file. Its first picture is read right away, so it is there when its scene comes.
    if (film.opened != film.asked) {
        film.pause = FIRST_WAIT;
        if (claim(film, next))
            go_on(film);
        return;
    }
    if (next == Next::Due || (film.textures[0] && !obs_source_showing(film.source)))
        return;
    if (next == Next::Failed) {
        // Its drive may come back. The last picture stays until then.
        film.wait += seconds;
        if (film.wait < film.pause)
            return;
        film.wait = 0;
        film.pause = std::min(film.pause * 2, LONGEST_WAIT);
        if (claim(film, next))
            go_on(film);
        return;
    }
    const float each = 1.f / static_cast<float>(film.header.rate);
    film.since += seconds;
    if (film.textures[0] && film.since < each)
        return;
    // Late ones are shown one after the other: nobody waits for a certain one.
    film.since = std::clamp(film.since - each, 0.f, each);
    film.pause = FIRST_WAIT;
    film.width = film.header.width;
    film.height = film.header.height;
    film.next = Next::Due;
}

// Colours are kept as brightness and two differences, which holds soft gradients: `image` has the differences
// in red and green, by how much they were stretched in blue, and the brightness in alpha.
constexpr char EFFECT[] = R"(
uniform float4x4 ViewProj;
uniform texture2d image;
uniform texture2d cover;

sampler_state smooth_edge {
    Filter = Linear;
    AddressU = Clamp;
    AddressV = Clamp;
};

struct Vertex {
    float4 pos : POSITION;
    float2 uv : TEXCOORD0;
};

Vertex Place(Vertex v)
{
    Vertex o;
    o.pos = mul(float4(v.pos.xyz, 1.0), ViewProj);
    o.uv = v.uv;
    return o;
}

float to_linear(float u)
{
    return (u <= 0.04045) ? (u / 12.92) : pow((u + 0.055) / 1.055, 2.4);
}

float3 Colour(float2 uv)
{
    float4 c = image.Sample(smooth_edge, uv);
    float stretch = c.b * 31.0 + 1.0;
    float o = (c.r - 16.0 / 31.0) / stretch;
    float g = (c.g - 32.0 / 63.0) / stretch;
    float3 rgb = saturate(float3(c.a + o - g, c.a + g, c.a - o - g));
    return float3(to_linear(rgb.r), to_linear(rgb.g), to_linear(rgb.b));
}

float4 Whole(Vertex v) : TARGET
{
    return float4(Colour(v.uv), 1.0);
}

float4 SeeThrough(Vertex v) : TARGET
{
    return float4(Colour(v.uv), cover.Sample(smooth_edge, v.uv).a);
}

technique Draw
{
    pass
    {
        vertex_shader = Place(v);
        pixel_shader = Whole(v);
    }
}

technique DrawSeeThrough
{
    pass
    {
        vertex_shader = Place(v);
        pixel_shader = SeeThrough(v);
    }
}
)";

// Made by the first film that is drawn, for all of them.
gs_effect_t *effect = nullptr;
bool can_draw = true;

void draw(void *data, gs_effect_t *)
{
    auto &film = *static_cast<Film *>(data);
    if (claim(film, Next::Due)) {
        show(film);
        film.shown_width = film.header.width;
        film.shown_height = film.header.height;
        // A film of one picture stays as it is.
        if (film.header.frames > 1)
            go_on(film);
        else
            film.next = Next::Due;
    }
    if (!film.textures[0])
        return;
    if (!effect && can_draw) {
        char *errors = nullptr;
        effect = gs_effect_create(EFFECT, "streamerz-film", &errors);
        can_draw = effect != nullptr;
        if (!can_draw)
            blog(LOG_WARNING, "Streamerz films can't be drawn: %s", errors ? errors : "");
        bfree(errors);
    }
    if (!effect)
        return;
    const bool srgb = gs_framebuffer_srgb_enabled();
    gs_enable_framebuffer_srgb(true);
    gs_blend_state_push();
    gs_blend_function(GS_BLEND_ONE, GS_BLEND_INVSRCALPHA);
    gs_effect_set_texture(gs_effect_get_param_by_name(effect, "image"), film.textures[0]);
    if (film.textures[1])
        gs_effect_set_texture(gs_effect_get_param_by_name(effect, "cover"), film.textures[1]);
    while (gs_effect_loop(effect, film.textures[1] ? "DrawSeeThrough" : "Draw"))
        gs_draw_sprite_subregion(film.textures[0], 0, 0, 0, film.shown_width, film.shown_height);
    gs_blend_state_pop();
    gs_enable_framebuffer_srgb(srgb);
}

void update(void *data, obs_data_t *settings)
{
    auto &film = *static_cast<Film *>(data);
    const std::string path = obs_data_get_string(settings, "file");
    const std::lock_guard held(film.lock);
    if (path == film.path)
        return;
    film.path = path;
    film.asked++;
}

void *create(obs_data_t *settings, obs_source_t *source)
{
    auto film = std::make_unique<Film>();
    film->source = source;
    update(film.get(), settings);
    return film.release();
}

void destroy(void *data)
{
    const std::unique_ptr<Film> film(static_cast<Film *>(data));
    shut(*film);
    obs_enter_graphics();
    for (auto *texture : film->textures)
        gs_texture_destroy(texture);
    obs_leave_graphics();
}

obs_properties_t *properties(void *)
{
    obs_properties_t *all = obs_properties_create();
    obs_properties_add_path(all, "file", "Film", OBS_PATH_FILE, "Streamerz film (*.szfilm)", nullptr);
    return all;
}
} // namespace

namespace streamerz {
void film_register()
{
    obs_source_info info{};
    info.id = "streamerz_film";
    info.type = OBS_SOURCE_TYPE_INPUT;
    info.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_CUSTOM_DRAW | OBS_SOURCE_SRGB;
    info.icon_type = OBS_ICON_TYPE_MEDIA;
    info.get_name = [](void *) { return "Streamerz film"; };
    info.create = create;
    info.destroy = destroy;
    info.update = update;
    info.get_width = [](void *data) -> uint32_t { return static_cast<Film *>(data)->width; };
    info.get_height = [](void *data) -> uint32_t { return static_cast<Film *>(data)->height; };
    info.get_properties = properties;
    info.video_tick = tick;
    info.video_render = draw;
    obs_register_source(&info);
}

void film_stop()
{
    if (!effect)
        return;
    obs_enter_graphics();
    gs_effect_destroy(effect);
    obs_leave_graphics();
    effect = nullptr;
}
} // namespace streamerz
