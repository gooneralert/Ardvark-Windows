#include "dm.hpp"
#include <chrono>
#include <thread>

// Aimbot loop (port of aimbot/run.mm). Mouse and camera aim run at a steady
// 240 Hz while the trigger key is held; silent aim uses the faster memory
// loop.

namespace aimbot {

namespace {

inline void spinPause() {
    YieldProcessor();
}

}

int run(bool) {
    uptr target = 0;
    std::string closest;
    auto next = std::chrono::steady_clock::now();

    while (!api::stopping()) {
        bool menu = false;
        if (!api::ready() || !features::on(features::Name::Aimbot)) {
            activationReset();
            silentReset();
            target = 0;
            input::wait(input::sequence(), 25);
            next = std::chrono::steady_clock::now();
            continue;
        }

        if (!localplayer::menuIsOpened(menu) || menu) {
            activationReset();
            silentPause();
            target = 0;
            input::wait(input::sequence(), 10);
            next = std::chrono::steady_clock::now();
            continue;
        }

        bool silent = aimbot::silent();
        if (closest != config::current().aimbot.closestTo) {
            closest = config::current().aimbot.closestTo;
            target = 0;
        }
        bool focusedNow = input::focused();
        activationUpdate(focusedNow, input::button(config::current().aimbot.trigger));
        bool held = triggerActive();
        if (held && (!focusedNow || config::current().aimbot.mode != "Mouse"))
            input::traceLoop(focusedNow, held, config::current().aimbot.mode == "Mouse");

        if (!silent)
            silentReset();

        if (focusedNow && held) {
            bool mouse = config::current().aimbot.mode == "Mouse";
            if (silent)
                silentMode(memory::base(), target);
            else if (mouse)
                mouseMode(memory::base(), target);
            else
                cameraMode(memory::base(), target);

            if (silent) {
                std::this_thread::sleep_for(std::chrono::milliseconds(3));
                next = std::chrono::steady_clock::now();
            } else {
                auto now = std::chrono::steady_clock::now();
                next += std::chrono::milliseconds(4);
                if (next <= now)
                    next = now + std::chrono::milliseconds(4);
                while (std::chrono::steady_clock::now() < next)
                    spinPause();
            }
        } else {
            silentReset();
            target = 0;
            input::wait(input::sequence(), 5);
            next = std::chrono::steady_clock::now();
        }
    }

    for (int i = 0; i < 1000 && !silentReset(); ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));

    return 0;
}

}
