#include "dm.hpp"
#include <stdlib.h>
#include <algorithm>
#include <random>

namespace triggerbot {

// Uniform integer in [0, bound) (replaces mac-only arc4random_uniform).
static uint32_t randomBelow(uint32_t bound) {
    static thread_local std::mt19937 rng{std::random_device{}()};
    return bound ? std::uniform_int_distribution<uint32_t>(0, bound - 1)(rng) : 0;
}

int reactionTime() {
    const auto& settings = config::current().triggerbot;

    if (!settings.randomizedReactionTime.enabled)
        return 0;

    auto min = std::max(settings.randomizedReactionTime.min, 0);
    auto max = std::max(settings.randomizedReactionTime.max, min);
    return min + static_cast<int>(randomBelow(static_cast<uint32_t>(max - min) + 1));
}

}
