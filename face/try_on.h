// SPDX-License-Identifier: GPL-2.0-or-later
// Included inside namespace face. One private draw, never a source in OBS's scene or filter list.
// The window asks for each picture through the same two buffers as the Stream page.
struct Mirror {
    struct Header {
        uint32_t magic, width, height, stride;
        std::atomic<uint64_t> want, seq, close, revision[2];
    };
    static_assert(sizeof(Header) <= 64 && std::atomic<uint64_t>::is_always_lock_free);
    Weak camera;
    unsigned width, height;
    streamerz::Shared memory;
    Filter filter{nullptr};
    uint64_t revision = 0, staged = 0;
    uint64_t alive = os_gettime_ns(), asked = 0;
    bool showing = false, pending = false;
    gs_texrender_t *picture = nullptr;
    gs_stagesurf_t *stage = nullptr;
    Fence fence;

    Mirror(obs_source_t *source, unsigned w, unsigned h)
        : camera(obs_source_get_weak_source(source), obs_weak_source_release), width(w), height(h),
          memory(64 + 8 * w * h, "face")
    {
        if (memory.data)
            new (memory.data) Header{0x57565A53, w, h, w * 4, 0, 0, 0, {0, 0}};
    }
    Header &header() { return *reinterpret_cast<Header *>(memory.data); }

    // Copies the drawn picture to where the window reads it.
    bool give()
    {
        uint8_t *from;
        uint32_t line;
        if (!gs_stagesurface_map(stage, &from, &line))
            return false;
        auto seq = header().seq.load() + 1;
        auto to = memory.data + 64 + (seq % 2) * width * height * 4;
        for (unsigned y = 0; y < height; ++y)
            memcpy(to + y * width * 4, from + y * line, width * 4);
        gs_stagesurface_unmap(stage);
        header().revision[seq % 2] = staged;
        header().seq.store(seq, std::memory_order_release);
        pending = false;
        return true;
    }
    // Graphics thread only. No readback until the GPU has finished, and no new draw without a reader.
    bool next(obs_source_t *source)
    {
        auto now = os_gettime_ns();
        if (!source || obs_source_removed(source) || header().close || now - alive > 2000000000)
            return false;
        if (pending && fence.ready() && !give())
            return false;
        if (pending)
            return true;
        auto want = header().want.load(std::memory_order_acquire);
        if (want == asked)
            return true;
        if (!showing) {
            obs_source_inc_showing(source);
            showing = true;
        }
        if (!obs_source_get_width(source) || !obs_source_get_height(source))
            return true;
        alive = now;
        asked = want;
        if (!picture)
            picture = gs_texrender_create(GS_BGRA, GS_ZS_NONE);
        if (!stage)
            stage = gs_stagesurface_create(width, height, GS_BGRA);
        if (!picture || !stage)
            return false;
        filter.sync(now);
        // Each picture of OBS is one of its own here, and has its own answer: what is tried on is as exact as what goes
        // on. This view may be a moment late, a look on it never is.
        filter.picture = obs_get_video_frame_time() + 1;
        filter.quality = Quality::Glued;
        auto frame = render(picture, width, height, [&] { filter.draw(source, width, height); });
        if (!frame)
            return false;
        gs_stage_texture(stage, frame);
        staged = revision;
        pending = fence.insert();
        if (!pending)
            return false;
        // It is drawn in a moment. Given now, the window has it a whole picture sooner.
        const auto until = obs_get_video_frame_time() + obs_get_frame_interval_ns() * 3 / 4;
        if (now = os_gettime_ns(); now < until)
            fence.wait(until - now);
        return !fence.ready() || give();
    }
    void stop(obs_source_t *source)
    {
        header().close = 1;
        if (showing && source)
            obs_source_dec_showing(source);
        filter.stop();
        fence.clear();
        gs_texrender_destroy(picture);
        gs_stagesurface_destroy(stage);
    }
};

static std::mutex mirror_lock;
static std::unique_ptr<Mirror> mirror;
static bool registered = false;

static void reflect(void *)
{
    std::unique_lock guard(mirror_lock, std::try_to_lock);
    if (!guard || !mirror)
        return;
    auto source = obs_weak_source_get_source(mirror->camera.get());
    if (!mirror->next(source)) {
        mirror->stop(source);
        mirror.reset();
    }
    obs_source_release(source);
}

static void stop_trying()
{
    if (registered)
        obs_remove_main_rendered_callback(reflect, nullptr);
    registered = false;
    if (mirror) {
        auto source = obs_weak_source_get_source(mirror->camera.get());
        mirror->stop(source);
        mirror.reset();
        obs_source_release(source);
    }
}

static const char *try_on(obs_source_t *source, obs_data_t *in, Request &call)
{
    std::string name = obs_data_get_string(in, "name");
    std::lock_guard guard(mirror_lock);
    if (name.empty()) {
        if (mirror)
            return "busy";
        auto w = obs_source_get_width(source), h = obs_source_get_height(source);
        if (!w || !h)
            return "no_input";
        double scale = std::min(1., 640. / std::max(w, h));
        auto view = std::make_unique<Mirror>(source, std::max(1u, unsigned(w * scale + .5)), std::max(1u, unsigned(h * scale + .5)));
        if (!view->memory.data)
            return "failed";
        mirror = std::move(view);
        if (!registered)
            obs_add_main_rendered_callback(reflect, nullptr);
        registered = true;
    } else if (!mirror || mirror->memory.name != name || !obs_weak_source_references_source(mirror->camera.get(), source)) {
        return "expired";
    }
    auto &f = mirror->filter;
    f.layers = std::move(call.layers);
    f.faces = unsigned(std::max(1, call.faces));
    if (call.smoothing >= 0)
        f.smoothing = unsigned(call.smoothing);
    if (call.sway >= 0)
        f.sway = call.sway;
    obs_data_set_int(call.out, "revision", ++mirror->revision);
    obs_data_set_string(call.out, "name", mirror->memory.name.c_str());
    return "ready";
}
