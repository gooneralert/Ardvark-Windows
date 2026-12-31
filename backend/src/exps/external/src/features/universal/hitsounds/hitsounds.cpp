#include "dm.hpp"
#include <windows.h>
#include <mmsystem.h>
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <map>
#include <string>
#include <thread>

// Hit sounds: plays a Windows system sound when you hit an enemy or shoot.
// Nothing is written to the game. Port of hitsounds.mm (NSSound -> WinMM
// PlaySoundW, async).

namespace hitsounds {

namespace {

constexpr double kHitWindow = 0.35; // seconds after a click in which an enemy health drop counts as your hit
constexpr DWORD kHitWindowMs = 350;

bool validSound(const std::string& name) {
    if (name.empty() || name.size() > 64)
        return false;
    for (unsigned char c : name) {
        if (c >= 128 || !(std::isalnum(c) || c == ' ' || c == '_' || c == '-'))
            return false;
    }
    return true;
}

// The UI offers the 14 macOS system sound names; map each onto a Windows
// system wav so the feature works without bundling Apple's sounds.
const char* windowsSound(const std::string& name) {
    struct Map {
        const char* name;
        const char* file;
    };
    static const Map map[] = {
        {"Basso", "Windows Background.wav"},
        {"Blow", "Windows Balloon.wav"},
        {"Bottle", "Windows Ding.wav"},
        {"Frog", "Windows Pop-up Blocked.wav"},
        {"Funk", "Windows Exclamation.wav"},
        {"Glass", "chimes.wav"},
        {"Hero", "tada.wav"},
        {"Morse", "Windows Notify.wav"},
        {"Ping", "notify.wav"},
        {"Pop", "Windows Menu Command.wav"},
        {"Purr", "Windows Hardware Insert.wav"},
        {"Sosumi", "Windows Notify Messaging.wav"},
        {"Submarine", "Windows Logon.wav"},
        {"Tink", "ding.wav"},
    };
    for (const auto& item : map) {
        if (_stricmp(item.name, name.c_str()) == 0)
            return item.file;
    }
    return nullptr;
}

void play(const std::string& sound, float volume) {
    if (!validSound(sound) || volume <= 0.0f)
        return;
    const char* file = windowsSound(sound);
    if (!file)
        return;

    char path[MAX_PATH]{};
    UINT len = GetWindowsDirectoryA(path, MAX_PATH);
    if (!len || len + 32 >= MAX_PATH)
        return;
    std::string full = std::string(path) + "\\Media\\" + file;
    // PlaySoundW has no volume control; the call is asynchronous so the hit
    // loop is never blocked by audio playback.
    if (!PlaySoundA(full.c_str(), nullptr, SND_FILENAME | SND_ASYNC | SND_NODEFAULT))
        MessageBeep(MB_OK);
}

} // namespace

int run(bool) {
    using clock = std::chrono::steady_clock;

    struct Previous {
        uintptr_t character = 0;
        float health = 0;
    };

    std::map<uintptr_t, Previous> health;
    bool clickDown = false;
    double lastClick = -1e9;

    while (!api::stopping()) {
        if (!api::ready()) {
            health.clear();
            clickDown = false;
            lastClick = -1e9;
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            continue;
        }

        const auto& settings = config::current();
        if (!settings.hitsounds.enabled) {
            health.clear();
            clickDown = false;
            lastClick = -1e9;
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            continue;
        }

        double now = std::chrono::duration<double>(clock::now().time_since_epoch()).count();
        bool focused = input::focused();
        bool click = focused && input::button(0);
        if (click)
            lastClick = now;

        bool shoot = settings.hitsounds.mode == "Shoot";
        bool hit = false;

        if (shoot) {
            hit = click && !clickDown;
        } else {
            auto local = localplayer::get().player;
            std::map<uintptr_t, Previous> current;

            for (auto player : gov::players()) {
                auto character = gov::character(player);
                auto humanoid = gov::humanoid(character);
                if (!memory::valid(humanoid))
                    continue;

                float value = 0;
                if (!memory::read(humanoid + Offsets::Humanoid::Health, &value, sizeof(value)) || !std::isfinite(value))
                    continue;

                auto found = health.find(player);
                bool dropped = found != health.end() && found->second.character == character &&
                    value < found->second.health - 1e-4f;
                bool enemy = player != local && !(memory::valid(local) && checks::sameTeam(player, local));
                if (dropped && enemy && now - lastClick < kHitWindow)
                    hit = true;

                current[player] = {character, value};
            }

            health = std::move(current);
        }

        clickDown = click;

        if (hit)
            play(settings.hitsounds.sound, settings.hitsounds.volume);

        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }

    return 0;
}

}
