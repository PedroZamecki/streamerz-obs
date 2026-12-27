// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <algorithm>
#include <atomic>
#include <cstring>
#include <memory>
#include <mutex>
#include <obs-module.h>
#include <string>
#include <util/platform.h>
#include <vector>

namespace face
{
constexpr char audio_id[] = "streamerz_mic_timing", audio_title[] = "Streamerz camera timing";

// Keeps a microphone in step with a camera that is shown later. The samples themselves wait: OBS smooths away a
// change of their times below 70 ms (libobs, source_output_audio_data), and its own sync offset is saved, so a crash
// would leave it wrong. A new delay is faded to in 20 ms, so nothing clicks.
struct Line {
    enum State { Leaving, Held, Gone };
    std::atomic<uint64_t> want{0}; // ns
    // One that nobody holds, also one that a crash left in a scene collection, takes itself off.
    std::atomic<int> state{Leaving};
    std::atomic<uint64_t> left{0};
    std::atomic<bool> straight{true};

    // Before it is on a microphone.
    void make()
    {
        auto audio = obs_get_audio();
        if (!audio)
            return; // No sound in this OBS: nothing to hold back.
        rate = audio_output_get_sample_rate(audio);
        planes = std::min<size_t>(audio_output_get_channels(audio), MAX_AV_PLANES);
        ring.assign(planes * size, 0);
    }
    void leave()
    {
        want = 0;
        left = os_gettime_ns();
        state = Leaving;
    }
    bool hold()
    {
        int was = Leaving;
        return state.compare_exchange_strong(was, Held);
    }

    // The audio thread.
    obs_audio_data *pass(obs_audio_data *audio)
    {
        if (ring.empty())
            return audio;
        // A 30 fps period is rounded down to 33333333 ns. It still lasts 1600 samples at 48 kHz.
        const auto ns = want.load(std::memory_order_relaxed);
        const auto asked = std::min(size_t((ns * rate + 500000000) / 1000000000), size - 1);
        const unsigned fade = rate / 50;
        // Most of the time nothing waits: the sound only has to be known, for when something does.
        if (!asked && !tap.now && !tap.next) {
            const size_t from = tap.at % size, first = std::min<size_t>(audio->frames, size - from);
            for (size_t p = 0; p < planes && audio->frames <= size; ++p)
                if (auto samples = reinterpret_cast<const float *>(audio->data[p])) {
                    std::copy_n(samples, first, ring.data() + p * size + from);
                    std::copy_n(samples + first, audio->frames - first, ring.data() + p * size);
                }
            tap.at += audio->frames;
            return audio;
        }
        auto end = tap;
        end.at += audio->frames;
        // Every channel goes the same way from the same place.
        for (size_t p = 0; p < planes; ++p) {
            auto samples = reinterpret_cast<float *>(audio->data[p]);
            if (!samples)
                continue;
            auto past = ring.data() + p * size;
            auto t = tap;
            for (uint32_t i = 0; i < audio->frames; ++i, ++t.at) {
                past[t.at % size] = samples[i];
                if (t.now == t.next && asked != t.now) {
                    t.next = asked;
                    t.faded = 0;
                }
                float out = past[(t.at - t.now) % size];
                if (t.now != t.next) {
                    float k = float(++t.faded) / float(fade);
                    out += (past[(t.at - t.next) % size] - out) * k * k * (3 - 2 * k);
                    if (t.faded == fade)
                        t.now = t.next;
                }
                samples[i] = out;
            }
            end = t;
        }
        tap = end;
        straight = !tap.now && !tap.next;
        return audio;
    }

  private:
    static constexpr size_t size = 16384; // 0.34 s. A power of two: `at` may wrap.
    struct Tap {
        size_t at = 0, now = 0, next = 0;
        unsigned faded = 0;
    } tap;
    std::vector<float> ring;
    size_t planes = 0;
    unsigned rate = 48000;
};

// The filter on the microphone.
struct Sound {
    std::shared_ptr<Line> line;
    obs_source_t *self;
    // OBS's tick, on its graphics thread.
    void tick()
    {
        auto &l = *line;
        if (l.state != Line::Leaving || (!l.straight && os_gettime_ns() - l.left < 500000000))
            return;
        auto mic = obs_filter_get_parent(self);
        int was = Line::Leaving;
        if (mic && l.state.compare_exchange_strong(was, Line::Gone))
            obs_source_filter_remove(mic, self);
    }
};

// The camera's end of it.
struct Microphone {
    // Held for the time of one word: the graphics thread sets the delay, a request the microphone.
    std::mutex lock;
    std::shared_ptr<Line> line;
    obs_source_t *filter = nullptr;
    bool wanted = false;

    void delay(uint64_t ns)
    {
        std::lock_guard guard(lock);
        if (line)
            line->want = ns;
    }
    // The filter fades out and takes itself off (tick).
    void release()
    {
        if (!filter)
            return;
        {
            std::lock_guard guard(lock);
            line->leave();
            line = nullptr;
        }
        obs_source_release(filter);
        filter = nullptr;
    }
    ~Microphone() { release(); }
    const char *state() const { return !wanted ? "off" : filter && obs_filter_get_parent(filter) ? "on" : "missing"; }

    // Only on a request. A renamed microphone is the same one. Two cameras never delay one.
    void set(const std::string &uuid)
    {
        wanted = !uuid.empty();
        if (!wanted)
            return release();
        auto mic = obs_get_source_by_uuid(uuid.c_str());
        if (mic && !obs_source_removed(mic) && (obs_source_get_output_flags(mic) & OBS_SOURCE_AUDIO)) {
            auto there = obs_source_get_filter_by_name(mic, audio_title);
            const bool ours = there && !strcmp(obs_source_get_id(there), audio_id);
            if (ours && data(there)->state == Line::Gone) {
                obs_source_release(there);
                there = nullptr;
            }
            if (there && there == filter) {
                obs_source_release(there);
            } else if (there && ours && data(there)->hold()) {
                take(there); // It was just leaving.
            } else if (there) {
                obs_source_release(there);
                release();
            } else if (auto made = obs_source_create_private(audio_id, audio_title, nullptr)) {
                data(made)->make();
                data(made)->hold();
                take(made);
                obs_source_filter_add(mic, made);
            }
        } else {
            release();
        }
        obs_source_release(mic);
    }

  private:
    static std::shared_ptr<Line> &data(obs_source_t *of) { return static_cast<Sound *>(obs_obj_get_data(of))->line; }
    void take(obs_source_t *made)
    {
        release();
        filter = made;
        std::lock_guard guard(lock);
        line = data(made);
    }
};

inline void register_audio()
{
    obs_source_info info{};
    info.id = audio_id;
    info.type = OBS_SOURCE_TYPE_FILTER;
    info.output_flags = OBS_SOURCE_AUDIO | OBS_SOURCE_CAP_DISABLED;
    info.get_name = [](void *) -> const char * { return audio_title; };
    info.create = [](obs_data_t *, obs_source_t *self) -> void * { return new Sound{std::make_shared<Line>(), self}; };
    info.destroy = [](void *data) { delete static_cast<Sound *>(data); };
    info.video_tick = [](void *data, float) { static_cast<Sound *>(data)->tick(); };
    info.filter_audio = [](void *data, obs_audio_data *audio) { return static_cast<Sound *>(data)->line->pass(audio); };
    obs_register_source(&info);
}
} // namespace face
