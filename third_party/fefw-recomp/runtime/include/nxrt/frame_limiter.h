// SPDX-License-Identifier: GPL-3.0-or-later
// Frame limiter for the low-latency design: begin_frame() waits for the frame's scheduled start BEFORE the caller samples input,
// so input is read as late as possible and the display queue stays short. The wait is a high-resolution waitable timer for
// the bulk and a spin on the performance counter for the last stretch. Schedules are absolute (next = previous + period), so
// the average rate does not drift for small hiccups; a frame that starts late is made up for by at most 10 % of a period (so
// the next interval is never shorter than 0.9 period: no catch-up bursts) and after a stall of more than 4 periods the
// schedule restarts from now.
#pragma once
#include <cstddef>
#include <cstdint>

namespace nxrt {

// The limiter's schedule, apart from the clock and the wait so that a test can drive it with made-up times (tests/gfx/test_frame_limiter.cpp).
// next() is called once per frame with the time the frame asked to start; it returns the time the frame is released.
struct FrameSchedule {
    static constexpr double kMaxCarryPeriods = 0.1;    // a late frame is made up for by at most this fraction of a period (no bursts)
    static constexpr double kResyncPeriods = 4.0;      // a schedule more than this many periods behind restarts from now
    bool has = false;
    double sched_ns = 0.0;      // scheduled start of the last frame (double, so a fractional period does not round away)
    double release_ns = 0.0;    // when the last frame was let go by design: its scheduled start, or its arrival when it came later

    // floor_ns (0 = none): the release is never sooner than this after the previous frame's release. It is measured from the release the
    // schedule intended, not from the time the thread really woke: a wake-up that comes late is the scheduler's noise, and a floor counted
    // from it would push every later frame back by that much with nothing to catch it up (at a cap 0.05 % under the refresh rate the mean
    // rate then falls under the display's and refreshes go by without a frame). A frame that ARRIVES late is different:
    // the frame after it waits the full floor from that arrival, so a late frame is never followed by an early one.
    double next(double now, double period, double floor_ns) {
        double n = now;
        if (has) {
            n = sched_ns + period;
            if (now > n + kResyncPeriods * period) n = now;                                       // stall: restart from now, no catch-up burst
            else if (now > n + kMaxCarryPeriods * period) n = now - kMaxCarryPeriods * period;    // late: carry only a little
            if (floor_ns > 0.0 && n < release_ns + floor_ns) n = release_ns + floor_ns;
        }
        has = true;
        sched_ns = n;
        release_ns = n > now ? n : now;
        return n;
    }
    void reset() { has = false; }
};

class FrameLimiter {
public:
    FrameLimiter();
    ~FrameLimiter();
    FrameLimiter(const FrameLimiter&) = delete;
    FrameLimiter& operator=(const FrameLimiter&) = delete;

    // 0 = unlimited (begin_frame never waits; it still records frame times). Safe to call from any thread.
    void set_target_fps(double fps);
    double target_fps() const;
    // The game's own frame rate (0 = none): the pace its console vsync would give it (the NVN window's present interval, nvn_present.cpp).
    // A game that steps its logic by a fixed amount per frame runs at its speed only at this rate, so the limiter waits for the lower of
    // the two rates whatever the target, the display's refresh rate and vsync. Safe to call from any thread.
    void set_game_fps(double fps);
    double game_fps() const;
    double effective_fps() const;       // the rate begin_frame paces to: the lower of target_fps and game_fps that is set (0 = none)

    // A floor under the interval between two frame starts, in ms (0 = none): with vsync on, the display's refresh period. A late frame is
    // carried by up to 10 % of a period, which at a cap 3 % under the refresh rate leaves the next interval under the refresh period; the
    // frame then queues behind the display and its present blocks. With the floor a late frame is never followed by an early one.
    // Counted from the previous frame's intended release (FrameSchedule::next), so an interval can be under the floor by the previous wake-up's lateness.
    void set_min_interval_ms(double ms);
    double min_interval_ms() const;

    // A function that runs at the very start of every begin_frame(), on the thread that calls it (the presenting thread). Play mode uses it to
    // apply present-mode changes at a point where nothing else touches the swapchain. nullptr removes it. Safe to call from any thread.
    using PreFrameFn = void (*)(void* user);
    void set_pre_frame_hook(PreFrameFn fn, void* user);

    // Call at the top of every frame, before polling input. Blocks until the scheduled start, returns the frame start time
    // in nanoseconds of the monotonic clock now_ns().
    uint64_t begin_frame();

    // The same wait without the pre-frame hook, for a limiter that runs on the thread that samples input (the game's main thread) while the hook
    // still has to run on the presenting thread: that thread calls run_pre_frame_hook() itself (S18).
    uint64_t begin_frame_nohook();
    void run_pre_frame_hook();

    // Restart the schedule (after a pause, a minimise, a mode change).
    void reset_schedule();

    struct Stats {
        uint64_t frames = 0;            // frame intervals measured (begin_frame calls minus one)
        double mean_ms = 0;             // mean interval between frame starts
        double min_ms = 0, max_ms = 0;
        double p99_ms = 0;              // 99th percentile of the intervals
        double stddev_ms = 0;
        double fps = 0;                 // 1000 / mean_ms
        // Limiter accuracy, separate from what the frame body costs: frames whose body finished before the scheduled start had to
        // wait ("waited"); for those, how late the start came against the schedule. A frame whose body overran the period
        // ("overran") starts at once and is not the limiter's doing.
        uint64_t waited = 0, overran = 0;
        double overran_fraction = 0;    // overran / (waited + overran)
        double late_p99_ms = 0, late_max_ms = 0;   // lateness of waited frames
        double late_over_half_ms = 0;   // fraction of the waited frames that started more than 0.5 ms late (a robust accuracy measure with few frames, unlike p99)
    };
    Stats stats() const;                // over the intervals since reset_stats() (at most the last 8192)
    // Recent moving average over the last `max_n` intervals, ignoring stalls > `max_sample_ms` (NS1 frame_rate.c STEP_SAMPLES=5).
    double recent_mean_ms(std::size_t max_n = 5, double max_sample_ms = 250.0) const;
    void reset_stats();

    // Last wait: how long begin_frame() slept/spun (ns), and how late the frame started against its schedule (ns, >= 0).
    uint64_t last_wait_ns() const;
    uint64_t last_late_ns() const;

    static uint64_t now_ns();           // QueryPerformanceCounter in nanoseconds

private:
    struct Impl;
    Impl* impl_;
};

// For a VRR (G-Sync / FreeSync) display with vsync on: a cap a little under the refresh rate keeps the frame rate inside the
// VRR window so that the display never falls back to the plain vsync queue. refresh - max(3, refresh^2 / 3600) (Blur
// Busters formula, at least 3 under), never below 1. 60 -> 57, 120 -> 116, 144 -> 138.24, 240 -> 224.
double suggest_vrr_cap(double refresh_hz);

// While the game loads (a black boot screen, a loading screen: a presented frame with almost no draws) no limiter waits: the loading code
// advances once per frame, so pacing it at 60 Hz stretches boot and loads. The NVN replay sets it ([display] unpaced_loading, default on).
void frame_limiter_set_unpaced(bool on);
bool frame_limiter_unpaced();

// The display rate the game's present interval counts in (nvn_present.cpp: its frame rate is hz / interval). 0 (default): [nvn]
// present_interval_hz. A game module that raises the game's own display rate sets it (fefw's fps120: 120). Safe from any thread.
void set_present_interval_hz(double hz);
double present_interval_hz_override();
}  // namespace nxrt
