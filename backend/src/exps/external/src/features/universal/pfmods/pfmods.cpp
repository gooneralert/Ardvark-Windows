#include "dm.hpp"
#include <atomic>
#include <chrono>
#include <cmath>
#include <initializer_list>
#include <limits>
#include <string>
#include <thread>
#include <vector>

// Phantom Forces weapon helpers. Each enabled mod overwrites numeric fields in
// the game's Luau tables through luagc::setgc. It runs only in place 292439477,
// like the "Phantom Forces" UI category.
//
// No recoil:
//  - "recoil" (deep): zeroes the impulse mean and variance of every recoil
//    layer (camera head/body, rotation, translation; hip and aim), so neither
//    the camera nor the gun model gets a kick. luagc re-zeroes the recorded
//    roots on every pass.
//  - hipfirespread / aimfirespread: zeroes the spread that accelerates the
//    gun's spread spring. The spring rotates the gun model, and the bullet
//    leaves along the barrel, so a still camera alone still scattered bullets.
//  - spread: zeroes the optional cone spread some guns carry.
// Sway: the walk and idle sway amplitudes of the gun model.
//
// The apply progress is reported through /pfmods/state for the loading bar in
// the Phantom Forces tab: a new mod list (or a new game) starts a setgc scan
// and the bar follows its page count until the pass is done. Unlock kills runs
// its own list in unlockkills.cpp and its progress is merged into the same bar.
namespace pfmods {

namespace {

std::atomic<int> dHits{0};
std::atomic<int> dCalls{0};
std::atomic<int> dItems{0};
std::atomic<bool> dApplying{false};
std::atomic<uint64_t> dSeq{0};
luagc::Progress dProgress;

// Target of a mod that is switched off. luagc keeps the hits of a parked item
// (NaN target) and writes nothing for it, so the item list never changes shape
// on a toggle: one heap scan covers every combination of mods.
constexpr double kOff = std::numeric_limits<double>::quiet_NaN();

void append(std::vector<luagc::Item>& items, std::initializer_list<const char*> keys, double value) {
    for (const char* key : keys)
        items.push_back({key, false, value, false});
}

void addCrosshair(std::vector<luagc::Item>& items, bool on, double size) {
    items.push_back({"crosssize", false, on ? size : kOff, false});
    items.push_back({"crossexpansion", false, on ? 0.0 : kOff, false});
    items.push_back({"crossspeed", false, on ? 100.0 : kOff, false});
    items.push_back({"crossdamper", false, on ? 1.0 : kOff, false});
}

template <typename Settings>
void buildItems(const Settings& settings, std::vector<luagc::Item>& items) {
    // Every key is always present; a mod that is off carries the parked target.
    const double sway = settings.sway ? 0.0 : kOff;
    append(items, {"walkswayamphipmult", "walkswayampaimmult", "walkswayrothipmult", "walkswayrotaimmult",
                      "idleswayamphipmult", "idleswayampaimmult", "swayamp", "swayspeed", "steadyspeed",
                      "breathspeed"}, sway);
    const double recoil = settings.recoil ? 0.0 : kOff;
    items.push_back({"recoil", false, recoil, false, true});
    // The current game build has no "aimfirespread" string; zeroing the hip
    // spread, the optional cone spread and the recoil table covers all of it.
    append(items, {"hipfirespread", "spread"}, recoil);
    append(items, {"timescale"}, settings.instantReload ? 0.0 : kOff);
    append(items, {"aimwalkspeedmult"}, settings.aimWalkSpeed ? settings.aimWalkSpeedMult : kOff);
    const bool crossSmall = settings.crosshair == "Small";
    const bool crossNone = settings.crosshair == "No Crosshair";
    addCrosshair(items, crossSmall || crossNone, crossNone ? 1000000000.0 : 1.0);
}

bool sameItems(const std::vector<luagc::Item>& left, const std::vector<luagc::Item>& right) {
    if (left.size() != right.size())
        return false;
    for (size_t i = 0; i < left.size(); ++i) {
        const luagc::Item& a = left[i];
        const luagc::Item& b = right[i];
        if (a.key != b.key || a.isBool != b.isBool || a.flag != b.flag || a.deep != b.deep ||
            a.bucket != b.bucket || a.sub != b.sub)
            return false;
        if (!a.isBool) {
            const bool aOff = std::isnan(a.num);
            const bool bOff = std::isnan(b.num);
            if (aOff != bOff || (!aOff && a.num != b.num))
                return false;
        }
    }
    return true;
}

bool itemActive(const luagc::Item& item) {
    return item.isBool || !std::isnan(item.num);
}

int activeItemCount(const std::vector<luagc::Item>& items) {
    int count = 0;
    for (const luagc::Item& item : items)
        if (itemActive(item))
            ++count;
    return count;
}

// True when an active target appears or changes. A toggle that only parks an
// item needs no rescan; turning a mod on or moving a slider does.
bool activeTargetChanged(const std::vector<luagc::Item>& items, const std::vector<luagc::Item>& last) {
    if (items.size() != last.size())
        return true;
    for (size_t i = 0; i < items.size(); ++i) {
        const luagc::Item& a = items[i];
        const luagc::Item& b = last[i];
        if (!itemActive(a))
            continue;
        if (!itemActive(b) || a.flag != b.flag || a.isBool != b.isBool)
            return true;
        if (!a.isBool && a.num != b.num)
            return true;
    }
    return false;
}

} // namespace

int run(bool) {
    // After the pass for a new mod list reaches a table, hide the bar at once:
    // the work is done, so there is no artificial hold. If no table matches
    // (lobby, loading screen, missing key), keep the bar in the applying state
    // for a short search window and never claim it is applied.
    constexpr auto searchTime = std::chrono::milliseconds(3000);
    std::vector<luagc::Item> lastItems;
    bool haveLast = false;
    bool applied = false;
    std::chrono::steady_clock::time_point searchUntil{};
    while (!api::stopping()) {
        if (!api::ready() || !games::phantomforces::inPlace()) {
            dHits.store(-1);
            dItems.store(0);
            dApplying.store(false);
            dProgress.reset();
            lastItems.clear();
            haveLast = false;
            applied = false;
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
            continue;
        }

        std::vector<luagc::Item> items;
        buildItems(config::current().pfmods, items);

        dItems.store(static_cast<int>(items.size()));
        if (items.empty()) {
            dHits.store(0);
            dApplying.store(false);
            dProgress.reset();
            lastItems.clear();
            haveLast = false;
            applied = false;
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            continue;
        }

        // A changed mod target (a toggle, a slider value or a new game) starts
        // the loading bar from zero for the pass that applies it. The parked
        // NaN target counts as a target value here, unlike setgc's cache match.
        const bool changed = !haveLast || !sameItems(items, lastItems);
        const bool rescan = haveLast && changed && activeTargetChanged(items, lastItems);
        if (changed) {
            lastItems = items;
            haveLast = true;
            applied = false;
            dProgress.reset();
            dApplying.store(true);
            searchUntil = std::chrono::steady_clock::now() + searchTime;
        }
        // Turning a mod on or changing a slider value forces one full heap
        // scan and write pass over the current live tables. The bar therefore
        // cannot finish while a live weapon table is still waiting for the
        // slow incremental page sweep.
        const int hits = luagc::setgc(items, &dProgress, rescan);
        dHits.store(hits);
        dCalls.fetch_add(1);
        if (!applied) {
            const int active = activeItemCount(items);
            std::vector<int> counts;
            const luagc::CacheStats st = luagc::stats(items, &counts);
            const bool complete = active == 0 ||
                (hits > 0 && st.activeItemsLast == active && st.activeHitsLast > 0 &&
                    st.missingItemsLast == 0 && st.unmetLast == 0);
            if (complete) {
                applied = true;
                dProgress.finish();
                dApplying.store(false);
                dSeq.fetch_add(1);
            }
        }
        if (!applied) {
            if (std::chrono::steady_clock::now() >= searchUntil)
                dApplying.store(false);
            else {
                dProgress.reset();
                dApplying.store(true);
            }
        }
        // One pass walks every hit, so keep it at 10 passes a second: new
        // weapon tables and fresh recoil roots are still picked up right away.
        // Sleep in short slices and wake early when the mod targets change, so a
        // toggle does not wait for the rest of the 100 ms.
        for (int slice = 0; slice < 10 && !api::stopping(); ++slice) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            if (!api::ready())
                break;
            std::vector<luagc::Item> next;
            buildItems(config::current().pfmods, next);
            if (!sameItems(next, lastItems))
                break;
        }
    }
    return 0;
}

std::string state() {
    std::vector<luagc::Item> items;
    buildItems(config::current().pfmods, items);
    std::vector<int> counts;
    const luagc::CacheStats st = luagc::stats(items, &counts);
    const bool unlockEnabled = config::current().unlockkills.enabled;
    const unlockkills::Status unlock = unlockkills::status();
    // A pass that stops updating its progress (a read that never returns, or a
    // machine too slow to finish one page) must not leave the bar stuck: after
    // Progress::kStallMs without an update the bar is reported as done. The
    // stalled flag stays true for diagnostics in /pfmods/state until the pass
    // moves again.
    const bool pfStalled = dApplying.load() && dProgress.stalled();
    const bool pfApplying = dApplying.load() && !pfStalled;
    const bool unlockApplying = unlock.applying && unlockEnabled;
    const bool applying = pfApplying || unlockApplying;
    int percent = 0;
    if (pfApplying && unlockApplying)
        percent = (dProgress.percent() + unlock.percent) / 2;
    else if (pfApplying)
        percent = dProgress.percent();
    else if (unlockApplying)
        percent = unlock.percent;

    std::string out = "{\"hits\":" + std::to_string(dHits.load()) + ",\"calls\":" + std::to_string(dCalls.load()) +
        ",\"items\":" + std::to_string(dItems.load()) + ",\"valueOk\":" + std::to_string(st.valueOkLast) +
        ",\"wroteLast\":" + std::to_string(st.wroteLast) + ",\"wroteTotal\":" + std::to_string(st.wroteTotal) +
        ",\"deepZeroedLast\":" + std::to_string(st.deepZeroedLast) +
        ",\"deepZeroedTotal\":" + std::to_string(st.deepZeroedTotal) +
        ",\"activeItems\":" + std::to_string(st.activeItemsLast) +
        ",\"activeHits\":" + std::to_string(st.activeHitsLast) +
        ",\"missingItems\":" + std::to_string(st.missingItemsLast) +
        ",\"unmet\":" + std::to_string(st.unmetLast) +
        ",\"applying\":" + (applying ? "true" : "false") + ",\"percent\":" + std::to_string(percent) +
        ",\"applySeq\":" + std::to_string(dSeq.load() + unlock.seq) +
        ",\"stalled\":" + (pfStalled ? "true" : "false") +
        ",\"timings\":{\"rebuildMs\":" + std::to_string(st.rebuildMs) +
        ",\"incrementalMs\":" + std::to_string(st.incrementalMs) +
        ",\"prepassMs\":" + std::to_string(st.prepassMs) +
        ",\"scanMs\":" + std::to_string(st.scanMs) +
        ",\"validateMs\":" + std::to_string(st.validateMs) +
        ",\"deepMs\":" + std::to_string(st.deepMs) +
        ",\"deadMs\":" + std::to_string(st.deadMs) +
        ",\"writeCalls\":" + std::to_string(st.writeCalls) +
        ",\"writeFast\":" + std::to_string(st.writeFast) +
        ",\"writeFallbacks\":" + std::to_string(st.writeFallbacks) +
        ",\"writeCallsTotal\":" + std::to_string(st.writeCallsTotal) +
        ",\"writeFastTotal\":" + std::to_string(st.writeFastTotal) +
        ",\"writeFallbacksTotal\":" + std::to_string(st.writeFallbacksTotal) +
        ",\"globals\":" + std::to_string(st.globals) +
        ",\"pages\":" + std::to_string(st.pages) + "}" +
        ",\"unlock\":{\"enabled\":" + (unlockEnabled ? "true" : "false") +
        ",\"applying\":" + (unlockApplying ? "true" : "false") +
        ",\"percent\":" + std::to_string(unlock.percent) + ",\"hits\":" + std::to_string(unlock.hits) + "},\"keys\":{";
    for (size_t i = 0; i < items.size(); ++i) {
        if (i)
            out += ',';
        out += '"' + items[i].key + "\":" + std::to_string(i < counts.size() ? counts[i] : 0);
    }
    return out + "}}";
}

} // namespace pfmods
