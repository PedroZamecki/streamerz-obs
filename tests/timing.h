// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <obs-module.h>
#include <ctime>
#ifdef _WIN32
#include <psapi.h>
#endif

static double cpu_seconds()
{
#ifdef _WIN32
    FILETIME created, exited, kernel, user;
    GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user);
    auto ticks = [](FILETIME time) { return (uint64_t(time.dwHighDateTime) << 32) + time.dwLowDateTime; };
    return double(ticks(kernel) + ticks(user)) * 1e-7;
#else
    return double(std::clock()) / CLOCKS_PER_SEC;
#endif
}

// Sample every tenth draw. Consume a result several frames later so measuring
// the GPU doesn't serialize the workload with the CPU.
struct Timing {
    unsigned n = 0;
    double total = 0;
#ifdef _WIN32
    gs_timer_t *timer = gs_timer_create();
    gs_timer_range_t *range = gs_timer_range_create();
    void begin()
    {
        if (timer && range) {
            gs_timer_range_begin(range);
            gs_timer_begin(timer);
        }
    }
    void end()
    {
        if (timer && range) {
            gs_timer_end(timer);
            gs_timer_range_end(range);
        }
    }
    void read()
    {
        uint64_t ticks, frequency;
        bool disjoint;
        if (timer && range && gs_timer_range_get_data(range, &disjoint, &frequency) && !disjoint && frequency &&
            gs_timer_get_data(timer, &ticks)) {
            total += 1000.0 * ticks / frequency;
            ++n;
        }
    }
    ~Timing()
    {
        gs_timer_destroy(timer);
        gs_timer_range_destroy(range);
    }
#else
    GLuint timer = 0;
    Timing() { glGenQueries(1, &timer); }
    void begin() { glBeginQuery(GL_TIME_ELAPSED, timer); }
    void end() { glEndQuery(GL_TIME_ELAPSED); }
    void read()
    {
        GLint ready = 0;
        glGetQueryObjectiv(timer, GL_QUERY_RESULT_AVAILABLE, &ready);
        if (ready) {
            GLuint64 ns;
            glGetQueryObjectui64v(timer, GL_QUERY_RESULT, &ns);
            total += double(ns) * 1e-6;
            ++n;
        }
    }
    ~Timing() { glDeleteQueries(1, &timer); }
#endif
};
