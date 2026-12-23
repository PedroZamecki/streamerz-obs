// SPDX-License-Identifier: GPL-2.0-or-later
// The sound levels of some inputs, for the mixer on the Stream page. OBS measures them for its own mixer's
// meters with the same object. Here they are written in memory Streamerz reads when it draws: obs-websocket's
// way is a message with every input in it twenty times a second.
//
// Streamerz raises `want` each time it reads. Three seconds without that and the meters go, so nothing
// depends on it saying goodbye.
#include "streamerz.h"
#include "memory.h"
#include <obs-audio-controls.h>
#include <util/platform.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <memory>
#include <mutex>
#include <new>
#include <vector>

namespace {
constexpr uint32_t MAGIC = 0x4C565A53; // "SZVL"
constexpr size_t METERS = 64, MAX_INPUTS = 64, MAX_SETS = 4;
constexpr uint64_t GONE = 3'000'000'000;

struct Header {
    uint32_t magic, count;
    uint64_t reserved;
    std::atomic<uint64_t> want, beat;
};
static_assert(sizeof(Header) <= METERS);

// One input's: decibels, for the left and the right side. `seq` goes up with each measure, so one that stands
// still is an input that sends no sound.
struct Meter {
    std::atomic<uint32_t> seq;
    std::atomic<float> magnitude[2], peak[2];
    uint32_t reserved[3];
};
static_assert(sizeof(Meter) == 32 && std::atomic<float>::is_always_lock_free);

struct Ear {
    obs_volmeter_t *meter = nullptr;
    // Only used while it sends its own sound (`heard`), so it is there.
    const obs_source_t *source = nullptr;
    Meter *to = nullptr;
};

struct Set {
    streamerz::Shared memory;
    std::vector<Ear> ears;
    uint64_t want = 0, alive = os_gettime_ns();

    explicit Set(size_t inputs) : memory(METERS + inputs * sizeof(Meter), "levels"), ears(inputs) {}
    // The meters go before the memory they write to.
    ~Set()
    {
        for (auto &ear : ears)
            obs_volmeter_destroy(ear.meter);
    }
    Set(const Set &) = delete;
    Set &operator=(const Set &) = delete;
};

std::mutex lock;
std::vector<std::unique_ptr<Set>> sets;

// On OBS's audio thread, for every bit of sound: only writes.
void heard(void *param, const float magnitude[MAX_AUDIO_CHANNELS], const float peak[MAX_AUDIO_CHANNELS],
           const float[MAX_AUDIO_CHANNELS])
{
    const auto &ear = *static_cast<Ear *>(param);
    const bool muted = obs_source_muted(ear.source);
    const int right = obs_volmeter_get_nr_channels(ear.meter) > 1 ? 1 : 0;
    for (int side = 0; side < 2; side++) {
        ear.to->magnitude[side].store(muted ? -INFINITY : magnitude[side * right], std::memory_order_relaxed);
        ear.to->peak[side].store(muted ? -INFINITY : peak[side * right], std::memory_order_relaxed);
    }
    ear.to->seq.fetch_add(1, std::memory_order_release);
}

void tick(void *, float seconds);

// With the lock held. Nothing runs while no set is open.
void listen(bool on)
{
    static bool ticking = false;
    if (ticking == on)
        return;
    ticking = on;
    on ? obs_add_tick_callback(tick, nullptr) : obs_remove_tick_callback(tick, nullptr);
}

// Lets go of the sets nobody reads. Runs on OBS's window thread: letting go waits for the audio thread.
void clean(void *)
{
    std::vector<std::unique_ptr<Set>> gone;
    const std::lock_guard held(lock);
    const uint64_t now = os_gettime_ns();
    for (auto &set : sets) {
        if (now - std::min(now, set->alive) > GONE)
            gone.push_back(std::move(set));
    }
    sets.erase(std::remove(sets.begin(), sets.end(), nullptr), sets.end());
    if (sets.empty())
        listen(false);
}

// Once a frame while a set is open. Each second it tells the readers that their set is there, and looks whether
// it is still read.
void tick(void *, float seconds)
{
    static float since = 0;
    since += seconds;
    if (since < 1.f)
        return;
    since = 0;
    std::unique_lock held(lock, std::try_to_lock);
    if (!held)
        return;
    const uint64_t now = os_gettime_ns();
    bool stale = false;
    for (auto &set : sets) {
        auto *header = reinterpret_cast<Header *>(set->memory.data);
        const uint64_t want = header->want.load(std::memory_order_relaxed);
        header->beat.fetch_add(1, std::memory_order_relaxed);
        if (want != set->want) {
            set->want = want;
            set->alive = now;
        }
        stale |= now - std::min(now, set->alive) > GONE;
    }
    if (stale)
        obs_queue_task(OBS_TASK_UI, clean, nullptr, false);
}
} // namespace

namespace streamerz {
void levels_open(obs_data_t *in, obs_data_t *out, void *)
{
    obs_data_array_t *inputs = obs_data_get_array(in, "inputs");
    const size_t count = inputs ? obs_data_array_count(inputs) : 0;
    const char *state = "invalid";
    if (count && count <= MAX_INPUTS) {
        auto set = std::make_unique<Set>(count);
        state = "failed";
        if (set->memory.data) {
            auto *header = new (set->memory.data) Header{};
            header->count = static_cast<uint32_t>(count);
            size_t found = 0;
            for (size_t i = 0; i < count; i++) {
                auto &ear = set->ears[i];
                ear.to = new (set->memory.data + METERS + i * sizeof(Meter)) Meter{};
                for (int side = 0; side < 2; side++) {
                    ear.to->magnitude[side] = -INFINITY;
                    ear.to->peak[side] = -INFINITY;
                }
                obs_data_t *item = obs_data_array_item(inputs, i);
                obs_source_t *source = obs_get_source_by_uuid(obs_data_get_string(item, "uuid"));
                obs_data_release(item);
                if (source && obs_source_get_output_flags(source) & OBS_SOURCE_AUDIO) {
                    ear.source = source;
                    ear.meter = obs_volmeter_create(OBS_FADER_LOG);
                    obs_volmeter_add_callback(ear.meter, heard, &ear);
                    if (obs_volmeter_attach_source(ear.meter, source))
                        found++;
                }
                obs_source_release(source);
            }
            header->magic = MAGIC;
            state = found ? "ready" : "no_input";
        }
        if (!strcmp(state, "ready")) {
            obs_data_set_string(out, "name", set->memory.name.c_str());
            obs_data_set_int(out, "count", static_cast<long long>(count));
            std::unique_ptr<Set> oldest;
            const std::lock_guard held(lock);
            if (sets.size() == MAX_SETS) {
                oldest = std::move(sets.front());
                sets.erase(sets.begin());
            }
            sets.push_back(std::move(set));
            listen(true);
        }
    }
    obs_data_array_release(inputs);
    obs_data_set_string(out, "state", state);
}

void levels_stop()
{
    const std::lock_guard held(lock);
    listen(false);
    sets.clear();
}
} // namespace streamerz
