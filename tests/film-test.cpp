// SPDX-License-Identifier: GPL-2.0-or-later
// Isolated Linux integration test: plays small films in libobs alone. Run inside xvfb-run.
#include "film.cpp"
#include <obs-nix-platform.h>
#include <X11/Xlib.h>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <unistd.h>

static void check(bool ok, const char *what)
{
    if (!ok) {
        fprintf(stderr, "Failed: %s\n", what);
        std::exit(1);
    }
}

static void put(std::string &to, uint32_t n)
{
    to.append(reinterpret_cast<const char *>(&n), 4);
}

// One colour: brightness, and half red (Co) and green (Cg) differences as the block keeps them.
static std::string block(uint8_t bright, uint16_t red, uint16_t green)
{
    std::string b(16, '\0');
    b[0] = b[1] = static_cast<char>(bright);
    const auto c = static_cast<uint16_t>(red << 11 | green << 5);
    memcpy(&b[8], &c, 2);
    memcpy(&b[10], &c, 2);
    return b;
}

static std::string head(uint32_t width, uint32_t height, uint32_t rate, uint32_t frames, uint32_t planes)
{
    std::string f("SZFILM1\0", 8);
    for (uint32_t n : {width, height, rate, frames, planes, 0u})
        put(f, n);
    return f;
}

// 6 by 6, so two blocks each way and an edge that is cut: white, then one block turns red, the first or another.
static std::string film(uint32_t planes, uint32_t turned = 0)
{
    auto f = head(6, 6, 10, 2, planes);
    const auto white = block(255, 16, 32), red = block(64, 31, 16);
    const std::string covered(2, '\xff'), half(2, '\x80'), rest(6, '\0');
    put(f, 1), put(f, 0), put(f, 4);
    for (int i = 0; i < 4; i++)
        f += white;
    if (planes == 2) {
        put(f, 1), put(f, 0), put(f, 4);
        for (int i = 0; i < 4; i++)
            f += (i == 3 ? half : covered) + rest;
    }
    for (const auto &first : {red, white}) {
        put(f, 1), put(f, turned), put(f, 1);
        f += first;
        if (planes == 2)
            put(f, 0);
    }
    return f;
}

static void write(const std::string &path, const std::string &bytes)
{
    std::ofstream(path, std::ios::binary) << bytes;
}

static obs_source_t *source;

static uint32_t pixel(uint32_t x, uint32_t y)
{
    static gs_texrender_t *render = nullptr;
    static gs_stagesurf_t *stage = nullptr;
    uint32_t colour = 0;
    obs_enter_graphics();
    if (!render) {
        render = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
        stage = gs_stagesurface_create(8, 8, GS_RGBA);
    }
    gs_texrender_reset(render);
    if (gs_texrender_begin_with_color_space(render, 8, 8, GS_CS_SRGB)) {
        vec4 none;
        vec4_zero(&none);
        gs_clear(GS_CLEAR_COLOR, &none, 0, 0);
        gs_ortho(0, 8, 0, 8, -100, 100);
        obs_source_video_render(source);
        gs_texrender_end(render);
        gs_stage_texture(stage, gs_texrender_get_texture(render));
        uint8_t *data;
        uint32_t pitch;
        if (gs_stagesurface_map(stage, &data, &pitch)) {
            memcpy(&colour, data + y * pitch + x * 4, 4);
            gs_stagesurface_unmap(stage);
        }
    }
    obs_leave_graphics();
    return colour;
}

static bool near(uint32_t is, uint32_t as)
{
    for (int i = 0; i < 32; i += 8) {
        if (std::abs(int(is >> i & 255) - int(as >> i & 255)) > 6)
            return false;
    }
    return true;
}

// Until this pixel is this colour.
static bool turns(uint32_t x, uint32_t y, uint32_t colour, int ms = 3000)
{
    for (; ms > 0; ms -= 5) {
        if (near(pixel(x, y), colour))
            return true;
        os_sleep_ms(5);
    }
    fprintf(stderr, "is %08x\n", pixel(x, y));
    return false;
}

static void play(const std::string &path)
{
    obs_data_t *settings = obs_data_create();
    obs_data_set_string(settings, "file", path.c_str());
    if (source)
        obs_source_update(source, settings);
    else
        source = obs_source_create("streamerz_film", "Film", settings, nullptr);
    obs_data_release(settings);
}

int main()
{
    XInitThreads();
    Display *display = XOpenDisplay(nullptr);
    check(display, "X display");
    obs_set_nix_platform(OBS_NIX_PLATFORM_X11_EGL);
    obs_set_nix_platform_display(display);
    check(obs_startup("en-US", nullptr, nullptr), "libobs");
    obs_video_info info{};
    info.graphics_module = "libobs-opengl.so";
    info.fps_num = 60;
    info.fps_den = 1;
    info.base_width = info.output_width = 320;
    info.base_height = info.output_height = 180;
    info.output_format = VIDEO_FORMAT_RGBA;
    check(obs_reset_video(&info) == OBS_VIDEO_SUCCESS, "libobs graphics");
    streamerz::film_register();

    const auto folder = std::filesystem::temp_directory_path() / ("film-test-" + std::to_string(getpid()));
    std::filesystem::create_directory(folder);
    const auto at = [&](const char *name) { return (folder / name).string(); };
    constexpr uint32_t WHITE = 0xffffffff, RED = 0xff0000ff, NOTHING = 0;

    write(at("whole"), film(1));
    play(at("whole"));
    check(source, "source");
    check(turns(1, 1, WHITE), "the first picture is there before it is shown");
    check(obs_source_get_width(source) == 6 && obs_source_get_height(source) == 6, "its size");
    check(near(pixel(7, 7), NOTHING), "nothing past its edge");
    os_sleep_ms(400);
    check(near(pixel(1, 1), WHITE), "stands still while hidden");

    obs_source_inc_showing(source);
    for (int i = 0; i < 3; i++) {
        check(turns(1, 1, RED), "the second picture");
        check(near(pixel(5, 5), WHITE), "only what changed is another");
        check(turns(1, 1, WHITE), "and round again");
    }

    write(at("below"), film(1, 3));
    play(at("below"));
    check(turns(5, 5, RED) && near(pixel(1, 1), WHITE) && near(pixel(1, 5), WHITE), "a part below goes to its place");
    check(turns(5, 5, WHITE), "and back");

    write(at("through"), film(2));
    play(at("through"));
    check(turns(5, 5, 0x80ffffff), "half see-through, its colours as they are");
    check(turns(1, 1, RED), "and it moves");

    // Cut short, not a film, too large, and gone: the last picture stays.
    const auto whole = film(1);
    write(at("short"), whole.substr(0, whole.size() - 40));
    play(at("short"));
    check(turns(5, 5, WHITE), "plays up to where it is cut");
    os_sleep_ms(500);
    check(near(pixel(5, 5), WHITE), "and keeps its last picture");
    write(at("other"), std::string(400, 'x'));
    write(at("large"), head(9000, 6, 10, 2, 1) + whole.substr(32));
    auto wild = whole;
    wild[37] = '\x7f';
    write(at("wild"), wild);
    for (const char *name : {"other", "large", "wild", "nowhere", ""}) {
        play(*name ? at(name) : "");
        os_sleep_ms(150);
        check(near(pixel(5, 5), WHITE), name);
    }

    // It comes back by itself when its file does.
    play(at("later"));
    os_sleep_ms(200);
    write(at("later"), film(2));
    check(turns(5, 5, 0x80ffffff, 6000), "a file that comes later is played");

    obs_source_dec_showing(source);
    obs_source_release(source);
    obs_wait_for_destroy_queue();
    streamerz::film_stop();
    std::filesystem::remove_all(folder);
    obs_shutdown();
    XCloseDisplay(display);
}
