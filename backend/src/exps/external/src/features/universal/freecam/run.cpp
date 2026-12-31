#include "dm.hpp"
#include <windows.h>
#include <timeapi.h>
#include <algorithm>
#include <chrono>
#include <thread>

// Freecam loop (port of freecam/run.mm). The mac version paced with
// mach_wait_until; here a steady_clock pacer with a 1 ms timer keeps the
// update cadence even.

namespace freecam {

namespace {

using Clock = std::chrono::steady_clock;

struct Pacer {
    Clock::time_point next = Clock::now();

    void wait(long long nanoseconds) {
        next += std::chrono::nanoseconds(nanoseconds);
        auto now = Clock::now();
        if (next < now)
            next = now;
        std::this_thread::sleep_until(next);
    }
};

}

int run(bool) {
    timeBeginPeriod(1);
    Pacer pacer;
    auto last = Clock::now();
    bool wasOn = false;

    while (!api::stopping()) {
        if (!api::ready() || !features::on(features::Name::Freecam)) {
            if (wasOn)
                reset();
            wasOn = false;
            last = Clock::now();
            pacer.wait(25'000'000);
            continue;
        }

        if (api::current()->flying) {
            last = Clock::now();
            pacer.wait(5'000'000);
            continue;
        }

        wasOn = true;
        auto now = Clock::now();
        float seconds = std::chrono::duration<float>(now - last).count();
        last = now;

        float x = 0;
        float y = 0;
        float z = 0;

        if (input::robloxFocused()) {
            const auto& keys = config::current().fly;
            x = input::key(keys.right) - input::key(keys.left);
            y = input::key(keys.up) - input::key(keys.down);
            z = input::key(keys.forward) - input::key(keys.back);
        } else {
            seconds = 0;
        }

        if (!update(x, y, z, std::min(seconds, 0.05f)))
            reset();
        pacer.wait(4'000'000);
    }

    reset();
    timeEndPeriod(1);
    return 0;
}

}
