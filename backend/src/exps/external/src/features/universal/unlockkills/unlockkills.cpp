#include "dm.hpp"
#include <atomic>
#include <chrono>
#include <thread>

// Phantom Forces unlock helper. The game checks two numeric table fields:
// "unlockkills" in attachment data and "unlockrank" in weapon data. Zeroing
// every table entry with these keys lets the game treat all unlocks as earned.
// Its apply progress is merged into the Phantom Forces loading bar by
// pfmods::state().
namespace unlockkills {

namespace {

std::atomic<bool> dApplying{false};
std::atomic<int> dHits{-1};
std::atomic<uint64_t> dSeq{0};
luagc::Progress dProgress;

} // namespace

int run(bool) {
    const std::vector<luagc::Item> items{
        {"unlockkills", false, 0.0, false},
        {"unlockrank", false, 0.0, false},
    };
    // Same bar rules as the weapon mods: hide the bar as soon as a pass
    // reaches a table, and never claim applied when nothing matched.
    constexpr auto searchTime = std::chrono::milliseconds(3000);
    bool fresh = true;
    bool applied = false;
    std::chrono::steady_clock::time_point searchUntil{};
    while (!api::stopping()) {
        if (!api::ready() || !games::phantomforces::inPlace() || !config::current().unlockkills.enabled) {
            dApplying.store(false);
            dHits.store(-1);
            dProgress.reset();
            fresh = true;
            applied = false;
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
            continue;
        }
        if (fresh) {
            fresh = false;
            applied = false;
            dProgress.reset();
            dApplying.store(true);
            searchUntil = std::chrono::steady_clock::now() + searchTime;
        }
        const int hits = luagc::setgc(items, &dProgress);
        dHits.store(hits);
        if (!applied && hits > 0) {
            applied = true;
            dProgress.finish();
            dApplying.store(false);
            dSeq.fetch_add(1);
        }
        if (!applied) {
            if (std::chrono::steady_clock::now() >= searchUntil)
                dApplying.store(false);
            else {
                dProgress.reset();
                dApplying.store(true);
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    return 0;
}

Status status() {
    Status out;
    // Hide a bar whose pass stopped updating its progress (see Progress::stalled).
    out.applying = dApplying.load() && !dProgress.stalled();
    out.percent = dProgress.percent();
    out.hits = dHits.load();
    out.seq = dSeq.load();
    return out;
}

} // namespace unlockkills
