#pragma once

#include <chrono>
#include <thread>
#ifdef _WIN32
#include <windows.h>
#endif

namespace engine {

// Pace frame starts so the sleep never ages an already sampled input.
// A late frame consumes the missed budget instead of triggering a burst.
class FramePacer {
    using Clock = std::chrono::steady_clock;
    Clock::time_point next{};
    unsigned previousRate = 0;
#ifdef _WIN32
    HANDLE timer = nullptr;
#endif

    void sleepUntil(Clock::time_point deadline) {
#ifdef _WIN32
        // A normal Windows sleep can round an 8 ms budget to a full 16 ms.
        // Use a per-thread wait without changing system-wide timer resolution.
        if (!timer)
            timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                          TIMER_MODIFY_STATE | SYNCHRONIZE);
        const auto remaining = deadline - Clock::now();
        if (remaining <= Clock::duration::zero()) return;
        LARGE_INTEGER due{};
        due.QuadPart = -std::chrono::ceil<std::chrono::duration<LONGLONG, std::ratio<1,10000000>>>(remaining).count();
        if (timer && SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE) &&
            WaitForSingleObject(timer, INFINITE) == WAIT_OBJECT_0) return;
#endif
        std::this_thread::sleep_until(deadline);
    }

public:
    FramePacer() = default;
    FramePacer(const FramePacer&) = delete;
    FramePacer& operator=(const FramePacer&) = delete;
    ~FramePacer() {
#ifdef _WIN32
        if (timer) CloseHandle(timer);
#endif
    }

    void wait(unsigned rate) {
        if (rate == 0) {
            previousRate = 0;
            return;
        }
        const auto period = std::chrono::nanoseconds(1000000000 / rate);
        const auto now = Clock::now();
        if (previousRate != rate || now >= next) next = now;
        else {
            sleepUntil(next);
            const auto woke = Clock::now();
            if (woke >= next + period) next = woke;
        }
        previousRate = rate;
        next += period;
    }
};

} // namespace engine

