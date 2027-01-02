#include "dm.hpp"
#include "json.hpp"
#include <cctype>
#include <charconv>
#include <cmath>
#include <initializer_list>
#include <limits>
#include <map>
#include <memory>

// Windows port of the mac config.mm (NSJSON/JSON5) on top of json.hpp and
// Windows virtual-key codes for bindings (input.cpp polls the same codes).

namespace config {

static const json::Value& rootOf(const Data& data) {
    static const json::Value empty;
    const auto* root = static_cast<const json::Value*>(data.root.get());
    return root ? *root : empty;
}

static const json::Value& sectionOf(const Data& data, const char* group) {
    return rootOf(data).at(group);
}

static const json::Value& fieldOf(const Data& data, const char* group, const char* key) {
    return sectionOf(data, group).at(key);
}

static Data keep(json::Value root) {
    Data data;
    data.root = std::make_shared<const json::Value>(std::move(root));
    data.read();
    return data;
}

bool Data::boolean(const char* group, const char* key) const {
    return fieldOf(*this, group, key).asBool();
}

int Data::integer(const char* group, const char* key) const {
    return fieldOf(*this, group, key).asInt();
}

float Data::number(const char* group, const char* key) const {
    return static_cast<float>(fieldOf(*this, group, key).asDouble());
}

std::string Data::text(const char* group, const char* key) const {
    return fieldOf(*this, group, key).asString();
}

std::vector<std::string> Data::strings(const char* group, const char* key) const {
    std::vector<std::string> out;
    const auto& list = fieldOf(*this, group, key);

    if (!list.isArray())
        return out;

    for (const auto& item : list.elements()) {
        if (!item.isString())
            return {};
        out.push_back(item.asString());
    }

    return out;
}

static bool rangeValue(const std::string& text, Range& out) {
    auto dash = text.find('-');
    if (dash == std::string::npos) return false;
    auto a = std::from_chars(text.data(), text.data() + dash, out.min);
    auto b = std::from_chars(text.data() + dash + 1, text.data() + text.size(), out.max);
    return a.ec == std::errc{} && b.ec == std::errc{} && a.ptr == text.data() + dash &&
        b.ptr == text.data() + text.size() && out.min >= 0 && out.min <= out.max;
}

Range Data::range(const char* group, const char* field) const {
    Range out;
    rangeValue(text(group, field), out);
    return out;
}

// Binding tokens (what BindPicker.jsx commits) to Windows VK / mouse codes.
static int lookup(const std::string& name) {
    std::string text;
    text.reserve(name.size());
    for (char c : name)
        text.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));

    static const std::map<std::string, int> names{
        {"left mouse", VK_LBUTTON}, {"left click", VK_LBUTTON},
        {"right mouse", VK_RBUTTON}, {"right click", VK_RBUTTON},
        {"middle mouse", VK_MBUTTON}, {"middle click", VK_MBUTTON},
        {"mouse 4", VK_XBUTTON1}, {"mouse 5", VK_XBUTTON2},
        {"shift", VK_SHIFT}, {"left shift", VK_LSHIFT}, {"right shift", VK_RSHIFT},
        {"control", VK_CONTROL}, {"ctrl", VK_CONTROL}, {"right control", VK_RCONTROL},
        {"option", VK_MENU}, {"alt", VK_MENU}, {"right option", VK_RMENU},
        {"command", VK_LWIN}, {"cmd", VK_LWIN}, {"windows", VK_LWIN}, {"right command", VK_RWIN},
        {"space", VK_SPACE}, {"tab", VK_TAB}, {"escape", VK_ESCAPE},
        {"caps lock", VK_CAPITAL}, {"num lock", VK_NUMLOCK},
        {"enter", VK_RETURN}, {"return", VK_RETURN}, {"↵", VK_RETURN},
        {"delete", VK_BACK}, {"backspace", VK_BACK}, {"forward delete", VK_DELETE},
        {"insert", VK_INSERT}, {"home", VK_HOME}, {"end", VK_END},
        {"page up", VK_PRIOR}, {"page down", VK_NEXT},
        {"left", VK_LEFT}, {"right", VK_RIGHT}, {"up", VK_UP}, {"down", VK_DOWN},
        {"-", VK_OEM_MINUS}, {"=", VK_OEM_PLUS}, {"[", VK_OEM_4}, {"]", VK_OEM_6},
        {"\\", VK_OEM_5}, {";", VK_OEM_1}, {"'", VK_OEM_7}, {",", VK_OEM_COMMA},
        {".", VK_OEM_PERIOD}, {"/", VK_OEM_2}, {"`", VK_OEM_3},
        {"f1", VK_F1}, {"f2", VK_F2}, {"f3", VK_F3}, {"f4", VK_F4}, {"f5", VK_F5},
        {"f6", VK_F6}, {"f7", VK_F7}, {"f8", VK_F8}, {"f9", VK_F9}, {"f10", VK_F10},
        {"f11", VK_F11}, {"f12", VK_F12}, {"f13", VK_F13}, {"f14", VK_F14}, {"f15", VK_F15},
        {"f16", VK_F16}, {"f17", VK_F17}, {"f18", VK_F18}, {"f19", VK_F19}, {"f20", VK_F20},
        {"f21", VK_F21}, {"f22", VK_F22}, {"f23", VK_F23}, {"f24", VK_F24},
        {"numpad 0", VK_NUMPAD0}, {"numpad 1", VK_NUMPAD1}, {"numpad 2", VK_NUMPAD2},
        {"numpad 3", VK_NUMPAD3}, {"numpad 4", VK_NUMPAD4}, {"numpad 5", VK_NUMPAD5},
        {"numpad 6", VK_NUMPAD6}, {"numpad 7", VK_NUMPAD7}, {"numpad 8", VK_NUMPAD8},
        {"numpad 9", VK_NUMPAD9},
        {"numpad period", VK_DECIMAL}, {"numpad .", VK_DECIMAL},
        {"numpad asterisk", VK_MULTIPLY}, {"numpad *", VK_MULTIPLY},
        {"numpad plus", VK_ADD}, {"numpad +", VK_ADD},
        {"numpad clear", VK_CLEAR},
        {"numpad slash", VK_DIVIDE}, {"numpad /", VK_DIVIDE},
        {"numpad enter", VK_RETURN}, {"numpad ↵", VK_RETURN},
        {"numpad minus", VK_SUBTRACT}, {"numpad -", VK_SUBTRACT},
        {"numpad equals", VK_OEM_PLUS}, {"numpad =", VK_OEM_PLUS},
    };

    auto it = names.find(text);
    if (it != names.end())
        return it->second;

    if (text.size() == 1) {
        char c = text[0];
        if (c >= 'a' && c <= 'z')
            return 'A' + (c - 'a');
        if (c >= '0' && c <= '9')
            return c;
    }

    return -1;
}

static bool parse(const json::Value& value, std::vector<int>& out, bool mouse) {
    // NSNumber covers JSON booleans as well (true -> 1, false -> 0).
    if (value.isBool() || value.isNumber()) {
        double n = value.asDouble();
        if (!std::isfinite(n) || n != std::trunc(n) || n < -1)
            return false;
        if (n < 0)
            return true;
        if (mouse) {
            // Numeric mouse buttons follow the UI order: left, middle, right,
            // mouse 4, mouse 5.
            static constexpr int buttons[] = {VK_LBUTTON, VK_MBUTTON, VK_RBUTTON, VK_XBUTTON1, VK_XBUTTON2};
            if (n >= static_cast<double>(std::size(buttons)))
                return false;
            out.push_back(buttons[static_cast<size_t>(n)]);
            return true;
        }
        if (n > 255)
            return false;
        out.push_back(static_cast<int>(n));
        return true;
    }

    if (!value.isString())
        return false;

    const std::string& text = value.asString();
    if (text.empty())
        return true;

    size_t start = 0;
    while (start < text.size()) {
        auto end = text.find('+', start);
        auto part = text.substr(start, end == std::string::npos ? std::string::npos : end - start);
        auto first = part.find_first_not_of(" \t\r\n");
        auto last = part.find_last_not_of(" \t\r\n");
        if (first == std::string::npos)
            return false;
        int code = lookup(part.substr(first, last - first + 1));
        if (code < 0)
            return false;
        out.push_back(code);
        if (end == std::string::npos)
            return true;
        start = end + 1;
    }
    return false;
}

static bool soundName(const std::string& name) {
    if (name.empty() || name.size() > 64)
        return false;

    for (unsigned char c : name) {
        if (c >= 128 || !(std::isalnum(c) || c == ' ' || c == '_' || c == '-'))
            return false;
    }
    return true;
}

static bool hexColor(const std::string& value) {
    if (value.size() != 7 || value[0] != '#')
        return false;
    for (size_t i = 1; i < value.size(); ++i) {
        if (!std::isxdigit(static_cast<unsigned char>(value[i])))
            return false;
    }
    return true;
}

static bool bindable(const std::string& group, const std::string& field) {
    if (group == "fisch")
        return field == "toggle_key" || field == "tranq_lane1" || field == "tranq_lane2" || field == "tranq_lane3" || field == "tranq_lane4" || field == "farm_pause_key" || field == "farm_stop_key";
    return field == "toggle" || ((group == "aimbot" || group == "clicktp" || group == "desync") && field == "trigger") || (group == "fly" && (field == "forward" || field == "back" || field == "left" || field == "right" || field == "up" || field == "down"));
}

std::vector<int> Data::binding(const char* group, const char* field) const {
    std::vector<int> out;
    bool mouse = std::string(field) == "trigger";
    if (!parse(fieldOf(*this, group, field), out, mouse))
        out.clear();
    return out;
}

void Data::read() {
    whitelist.aimbotUniversal = boolean("whitelist", "aimbot_universal");
    whitelist.espUniversal = boolean("whitelist", "esp_universal");
    whitelist.hitboxexpanderUniversal = boolean("whitelist", "hitboxexpander_universal");
    whitelist.radarUniversal = boolean("whitelist", "radar_universal");
    whitelist.players = strings("whitelist", "players");
    whitelist.aimbot = strings("whitelist", "aimbot");
    whitelist.esp = strings("whitelist", "esp");
    whitelist.hitboxexpander = strings("whitelist", "hitboxexpander");

    for (auto* list : {&whitelist.players, &whitelist.aimbot, &whitelist.esp, &whitelist.hitboxexpander}) {
        for (auto& name : *list)
            for (auto& c : name)
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }

    esp.enabled = boolean("esp", "enabled");
    esp.style = text("esp", "style");
    esp.box = boolean("esp", "box");
    esp.toggle = binding("esp", "toggle");
    esp.stabilizer = boolean("esp", "stabilizer");
    esp.smoothing = boolean("esp", "smoothing");
    esp.friendcheck = boolean("esp", "friendcheck");
    esp.allowLocalplayer = boolean("esp", "allow_localplayer");
    esp.allowLocalplayerTeam = boolean("esp", "allow_localplayer_team");
    esp.humanoids = boolean("esp", "humanoids");
    esp.playerName = boolean("esp", "player_name");
    esp.healthLabel = boolean("esp", "health_label");
    esp.healthBar = boolean("esp", "health_bar");
    esp.offscreenArrows = boolean("esp", "offscreen_arrows");
    esp.distanceLimitMax = number("esp", "distance_limit_max");

    aimbot.enabled = boolean("aimbot", "enabled");
    aimbot.toggle = binding("aimbot", "toggle");
    aimbot.trigger = binding("aimbot", "trigger");
    aimbot.activation = text("aimbot", "activation");
    if (aimbot.activation != "Hold" && aimbot.activation != "Toggle" && aimbot.activation != "Always")
        aimbot.activation = "Hold";
    aimbot.mode = text("aimbot", "mode");
    aimbot.part = text("aimbot", "part");
    aimbot.closestTo = text("aimbot", "closest_to");
    aimbot.lockOn = boolean("aimbot", "lock_on");
    aimbot.silentHelpers = boolean("aimbot", "silent_helpers");
    aimbot.teamcheck = boolean("aimbot", "teamcheck");
    aimbot.friendcheck = boolean("aimbot", "friendcheck");
    aimbot.alivecheck = boolean("aimbot", "alivecheck");
    aimbot.wallcheck = boolean("aimbot", "wallcheck");
    aimbot.forcefieldcheck = boolean("aimbot", "forcefieldcheck");
    aimbot.humanoids = boolean("aimbot", "humanoids");
    const float smoothness = number("aimbot", "smoothness");
    // A config without an aimbot section gets number() == 0; keep the default.
    aimbot.smoothness = smoothness > 0.0f ? std::clamp(smoothness, 0.05f, 2.0f) : 1.0f;

    fovcircle.enabled = boolean("fovcircle", "enabled");
    fovcircle.fill = boolean("fovcircle", "fill");
    fovcircle.fillTransparency = number("fovcircle", "fill_transparency");
    fovcircle.radius = number("fovcircle", "radius");
    fovcircle.thickness = number("fovcircle", "thickness");
    fovcircle.color = text("fovcircle", "color");

    radar.enabled = boolean("radar", "enabled");
    radar.buildings = boolean("radar", "buildings");
    radar.players = boolean("radar", "players");
    radar.playerGlow = boolean("radar", "player_glow");
    radar.allowLocalplayerTeam = boolean("radar", "allow_localplayer_team");
    radar.setRoofOpacity = boolean("radar", "set_roof_opacity");
    radar.humanoids = boolean("radar", "humanoids");
    radar.size = number("radar", "size");
    radar.roofOpacity = std::clamp(number("radar", "roof_opacity"), 0.0f, 100.0f);

    triggerbot.enabled = boolean("triggerbot", "enabled");
    triggerbot.toggle = binding("triggerbot", "toggle");
    triggerbot.shareAimbotChecks = boolean("triggerbot", "share_aimbot_checks");
    triggerbot.teamcheck = boolean("triggerbot", "teamcheck");
    triggerbot.friendcheck = boolean("triggerbot", "friendcheck");
    triggerbot.alivecheck = boolean("triggerbot", "alivecheck");
    triggerbot.wallcheck = boolean("triggerbot", "wallcheck");
    triggerbot.forcefieldcheck = boolean("triggerbot", "forcefieldcheck");
    triggerbot.delay = integer("triggerbot", "delay");
    triggerbot.randomizedDelay = range("triggerbot", "randomized_delay_range");
    triggerbot.randomizedDelay.enabled = boolean("triggerbot", "randomized_delay");
    triggerbot.randomizedReactionTime = range("triggerbot", "randomized_reaction_time_range");
    triggerbot.randomizedReactionTime.enabled = boolean("triggerbot", "randomized_reaction_time");
    triggerbot.humanoids = boolean("triggerbot", "humanoids");

    hitsounds.enabled = boolean("hitsounds", "enabled");
    hitsounds.mode = text("hitsounds", "mode");
    if (hitsounds.mode != "Damage" && hitsounds.mode != "Shoot")
        hitsounds.mode = "Damage";
    hitsounds.sound = text("hitsounds", "sound");
    if (!soundName(hitsounds.sound))
        hitsounds.sound = "Ping";
    hitsounds.volume = std::clamp(number("hitsounds", "volume"), 0.0f, 100.0f);

    fly.enabled = boolean("fly", "enabled");
    fly.toggle = binding("fly", "toggle");
    fly.speed = number("fly", "speed");
    fly.hover = number("fly", "hover");
    fly.forward = binding("fly", "forward");
    fly.left = binding("fly", "left");
    fly.back = binding("fly", "back");
    fly.right = binding("fly", "right");
    fly.up = binding("fly", "up");
    fly.down = binding("fly", "down");

    walkspeed.enabled = boolean("walkspeed", "enabled");
    walkspeed.speed = number("walkspeed", "speed");

    jumppower.enabled = boolean("jumppower", "enabled");
    jumppower.value = number("jumppower", "value");

    jumpheight.enabled = boolean("jumpheight", "enabled");
    jumpheight.value = number("jumpheight", "value");

    usejumppower.enabled = boolean("usejumppower", "enabled");
    usejumppower.value = boolean("usejumppower", "value");

    velocityspeed.enabled = boolean("velocityspeed", "enabled");
    velocityspeed.speed = number("velocityspeed", "speed");

    freecam.enabled = boolean("freecam", "enabled");
    freecam.toggle = binding("freecam", "toggle");
    freecam.speed = number("freecam", "speed");

    infjump.enabled = boolean("infjump", "enabled");
    infjump.toggle = binding("infjump", "toggle");

    clicktp.enabled = boolean("clicktp", "enabled");
    clicktp.toggle = binding("clicktp", "toggle");
    clicktp.trigger = binding("clicktp", "trigger");

    antivoid.enabled = boolean("anti_void", "enabled");
    {
        const auto& distance = fieldOf(*this, "anti_void", "rescue_distance");
        antivoid.rescueDistance = distance.isNull() ? 100.0f : std::clamp(static_cast<float>(distance.asDouble()), 0.0f, 10000.0f);
    }

    hitboxexpander.enabled = boolean("hitboxexpander", "enabled");
    hitboxexpander.size = number("hitboxexpander", "size");
    hitboxexpander.friendcheck = boolean("hitboxexpander", "friendcheck");
    hitboxexpander.humanoids = boolean("hitboxexpander", "humanoids");
    hitboxexpander.allowLocalplayer = boolean("hitboxexpander", "allow_localplayer");
    hitboxexpander.allowLocalplayerTeam = boolean("hitboxexpander", "allow_localplayer_team");

    gravity.enabled = boolean("gravity", "enabled");
    gravity.value = number("gravity", "value");

    fullbright.enabled = boolean("fullbright", "enabled");

    fov.enabled = boolean("fov", "enabled");
    fov.value = number("fov", "value");

    nofog.enabled = boolean("nofog", "enabled");
    unlockedcamerazoom.enabled = boolean("unlockedcamerazoom", "enabled");

    spectate.enabled = boolean("spectate", "enabled");
    spectate.username = text("spectate", "username");

    noclip.enabled = boolean("noclip", "enabled");
    noclip.toggle = binding("noclip", "toggle");

    desync.enabled = boolean("desync", "enabled");
    desync.toggle = binding("desync", "toggle");
    desync.trigger = binding("desync", "trigger");
    desync.showPosition = boolean("desync", "show_position");

    fischinstantcatch.enabled = boolean("fischinstantcatch", "enabled");
    unlockkills.enabled = boolean("unlockkills", "enabled");

    pfmods.sway = boolean("pfmods", "sway");
    pfmods.recoil = boolean("pfmods", "recoil");
    pfmods.instantReload = boolean("pfmods", "instant_reload");
    pfmods.aimWalkSpeed = boolean("pfmods", "aimwalkspeed");
    {
        const auto& aimWalkMult = fieldOf(*this, "pfmods", "aimwalkspeed_mult");
        pfmods.aimWalkSpeedMult = aimWalkMult.isNull() ? 1.0f : std::clamp(static_cast<float>(aimWalkMult.asDouble()), 1.0f, 4.0f);
    }
    pfmods.crosshair = text("pfmods", "crosshair");
    if (pfmods.crosshair != "Small" && pfmods.crosshair != "No Crosshair")
        pfmods.crosshair = "Off";

    pftracers.enabled = boolean("pftracers", "enabled");
    pftracers.style = text("pftracers", "style");
    if (pftracers.style != "Solid" && pftracers.style != "Neon" && pftracers.style != "Pulse" &&
        pftracers.style != "Rainbow" && pftracers.style != "Flicker" && pftracers.style != "Rope")
        pftracers.style = "Rainbow";
    {
        const auto& fade = fieldOf(*this, "pftracers", "fade_time");
        float fadeValue = fade.isNumber() ? static_cast<float>(fade.asDouble()) : 3.0f;
        pftracers.fadeTime = std::isfinite(fadeValue) ? std::clamp(fadeValue, 0.1f, 10.0f) : 3.0f;
        const auto& thick = fieldOf(*this, "pftracers", "thickness");
        float thickValue = thick.isNumber() ? static_cast<float>(thick.asDouble()) : 2.0f;
        pftracers.thickness = std::isfinite(thickValue) ? std::clamp(thickValue, 0.5f, 10.0f) : 2.0f;
        const auto& seg = fieldOf(*this, "pftracers", "segments");
        int segValue = seg.isNumber() ? static_cast<int>(seg.asDouble()) : 5;
        pftracers.segments = std::clamp(segValue, 1, 100);
    }
    pftracers.primaryColor = text("pftracers", "primary_color");
    if (!hexColor(pftracers.primaryColor))
        pftracers.primaryColor = "#ff0040";
    pftracers.secondaryColor = text("pftracers", "secondary_color");
    if (!hexColor(pftracers.secondaryColor))
        pftracers.secondaryColor = "#70001a";

    btools.enabled = boolean("btools", "enabled");
    btools.tool = text("btools", "tool");
    if (btools.tool != "Hammer" && btools.tool != "Grab" && btools.tool != "Clone")
        btools.tool = "Hammer";

    {
        auto fbool = [&](const char* key) { return boolean("fisch", key); };
        auto fint = [&](const char* key, int lo, int hi, int fallback) {
            const auto& v = fieldOf(*this, "fisch", key);
            if (!v.isNumber() || !std::isfinite(v.asDouble()))
                return fallback;
            return std::clamp(static_cast<int>(std::lround(v.asDouble())), lo, hi);
        };
        auto ffloat = [&](const char* key, float lo, float hi, float fallback) {
            const auto& v = fieldOf(*this, "fisch", key);
            if (!v.isNumber())
                return fallback;
            float n = static_cast<float>(v.asDouble());
            return std::isfinite(n) ? std::clamp(n, lo, hi) : fallback;
        };
        auto fstr = [&](const char* key, std::initializer_list<const char*> allowed, const char* fallback) {
            auto v = text("fisch", key);
            for (auto item : allowed)
                if (v == item)
                    return v;
            return std::string(fallback);
        };

        fisch.enabled = fbool("enabled");
        fisch.toggleKey = binding("fisch", "toggle_key");
        fisch.autoEquip = fbool("auto_equip");
        fisch.autoCast = fbool("auto_cast");
        fisch.autoShake = fbool("auto_shake");
        fisch.shakeMethod = fstr("shake_method", {"Enter spam", "Click", "Both", "Value your client sends"}, "Enter spam");
        fisch.shakeDelay = ffloat("shake_delay", 0.02f, 1.0f, 0.08f);
        fisch.autoReel = fbool("auto_reel");
        fisch.reelOnlyAuto = fbool("reel_only_auto");
        fisch.reelMode = fstr("reel_mode", {"Space (default)", "Click box"}, "Space (default)");
        fisch.reelCps = fint("reel_cps", 1, 60, 20);
        fisch.tolerance = fint("tolerance", 0, 100, 40);
        fisch.perfectPct = fint("perfect_pct", 0, 100, 80);
        fisch.rodSlot = fstr("rod_slot", {"1", "2", "3", "4", "5", "6", "7", "8", "9"}, "1");
        fisch.breaks = fbool("breaks");
        fisch.breakEveryH = fint("break_every_h", 0, 24, 2);
        fisch.breakEveryM = fint("break_every_m", 0, 59, 0);
        fisch.breakEveryVar = fint("break_every_var", 0, 60, 15);
        fisch.breakDurH = fint("break_dur_h", 0, 12, 0);
        fisch.breakDurM = fint("break_dur_m", 0, 59, 10);
        fisch.breakDurVar = fint("break_dur_var", 0, 30, 3);
        fisch.castPct = fint("cast_pct", 1, 200, 100);
        fisch.castVar = fint("cast_var", 0, 50, 0);
        fisch.guiInsetY = fint("gui_inset_y", 0, 100, 0);
        fisch.castWait = ffloat("cast_wait", 0.0f, 10.0f, 0.5f);
        fisch.castWaitVar = ffloat("cast_wait_var", 0.0f, 5.0f, 0.15f);
        fisch.adjust = fbool("adjust");
        fisch.adjustEvery = fint("adjust_every", 20, 300, 50);
        fisch.adjustSpread = fint("adjust_spread", 0, 90, 25);
        fisch.clickX = fint("click_x", 0, 5120, 700);
        fisch.clickY = fint("click_y", 0, 2880, 880);
        fisch.clickW = fint("click_w", 20, 5120, 1100);
        fisch.clickH = fint("click_h", 20, 2880, 90);
        fisch.pinionNoteMode = fbool("pinion_note_mode");
        fisch.pinionStyle = fstr("pinion_style", {"Perfect catch", "Notes"}, "Perfect catch");
        fisch.pinionRisk = fint("pinion_risk", 0, 100, 20);
        fisch.pinionWindow = fint("pinion_window", 60, 600, 450);
        fisch.tranqRhythm = fbool("tranq_rhythm");
        fisch.tranqLane1 = binding("fisch", "tranq_lane1");
        fisch.tranqLane2 = binding("fisch", "tranq_lane2");
        fisch.tranqLane3 = binding("fisch", "tranq_lane3");
        fisch.tranqLane4 = binding("fisch", "tranq_lane4");
        fisch.stellarAutoClick = fbool("stellar_auto_click");
        fisch.stellarReady = fint("stellar_ready", 1, 100, 70);
        fisch.stellarWait = fint("stellar_wait", 0, 400, 100);
        fisch.stellarHold = fint("stellar_hold", 10, 200, 50);
        fisch.stellarGap = fint("stellar_gap", 0, 300, 50);
        fisch.stellarInset = fbool("stellar_inset");
        fisch.stellarOffX = fint("stellar_off_x", -200, 200, 0);
        fisch.stellarOffY = fint("stellar_off_y", -200, 200, 0);
        fisch.appraise = fbool("appraise");
        fisch.appraiseSwap = fbool("appraise_swap");
        fisch.appraiseUntil = fstr("appraise_until", {"Mutation", "Weight"}, "Mutation");
        fisch.appraiseMutation = text("fisch", "appraise_mutation");
        if (fisch.appraiseMutation.empty())
            fisch.appraiseMutation = "Any Mutation";
        fisch.appraiseWeight = text("fisch", "appraise_weight");
        fisch.bigBar = fbool("big_bar");
        fisch.bigBarPct = fint("big_bar_pct", 0, 100, 100);
        fisch.farmGlowworm = fbool("farm_glowworm");
        fisch.farmPauseKey = binding("fisch", "farm_pause_key");
        fisch.farmStopKey = binding("fisch", "farm_stop_key");
        fisch.stabHelper = fbool("stab_helper");
        fisch.harpoonHelper = fbool("harpoon_helper");
        fisch.megalodonEsp = fbool("megalodon_esp");
        fisch.isonadeEsp = fbool("isonade_esp");
        fisch.tpIsland = text("fisch", "tp_island");
        fisch.tpPoint = text("fisch", "tp_point");
        fisch.tpSpot = text("fisch", "tp_spot");
        fisch.tpNpc = text("fisch", "tp_npc");
        fisch.tpGps = text("fisch", "tp_gps");
        fisch.customName = text("fisch", "custom_name");
    }

    // Chams: standalone toggle + type (Ardvark EngineChams style table). ESP
    // style "Engine_Chams" is the legacy switch and still turns chams on with
    // the old Wireframe/Ghost look.
    chams.enabled = boolean("chams", "enabled") || (esp.enabled && esp.style == "Engine_Chams");
    chams.style = text("chams", "style");
    chams.type = text("chams", "type");
    {
        const std::string types[] = {"Default", "Ghost", "Simple Wireframe", "Colored Frame", "Colored", "Smoke No Shadow", "Smoke", "Invisible"};
        bool known = false;
        for (const auto& name : types)
            if (chams.type == name) known = true;
        if (!known)
            chams.type = chams.style == "Wireframe" ? "Simple Wireframe" : "Ghost";
    }
    auto color = text("chams", "color");
    const std::string colors[] = {"Red", "Green", "Yellow", "Blue", "Pink", "Cyan", "Normal"};
    chams.colorIndex = 1;
    for (int i = 0; i < 7; i++)
        if (color == colors[i]) chams.colorIndex = i;
}

static void migrateWhitelist(json::Value& root) {
    json::Value* whitelist = root.find("whitelist");
    if (!whitelist || !whitelist->isObject())
        return;

    const json::Value legacy = whitelist->at("universal");
    bool enabled = legacy.isBool() && legacy.asBool();
    for (const char* key : {"aimbot_universal", "esp_universal", "hitboxexpander_universal", "radar_universal"})
        if (!whitelist->contains(key)) (*whitelist)[key] = json::Value(enabled);
    whitelist->erase("universal");
}

static void migrateDesync(json::Value& root) {
    json::Value* desync = root.find("desync");
    if (!desync || !desync->isObject())
        return;
    if (!desync->contains("show_position"))
        (*desync)["show_position"] = json::Value(false);
}

static void migrateColor(json::Value& chams) {
    const json::Value old = chams.at("color_index");
    static const char* const colors[] = {"Red", "Green", "Yellow", "Blue", "Pink", "Cyan", "Normal"};
    if (!chams.contains("color") && old.isNumber()) {
        double index = old.asDouble();
        if (index == std::trunc(index) && index >= 0 && index < 7)
            chams["color"] = json::Value(colors[static_cast<int>(index)]);
    }
    chams.erase("color_index");
}

// The aim speed multiplier became aim smoothness (0.05 = least smoothing,
// 2 = smoothest). Old configs keep their feel through sensitivity^-0.25,
// clamped to the new range and rounded to two decimals.
static void migrateAimbot(json::Value& aimbot) {
    json::Value* legacy = aimbot.find("sensitivity");
    if (legacy) {
        double sensitivity = 1.0;
        if (legacy->isNumber()) {
            sensitivity = legacy->asDouble();
            if (!std::isfinite(sensitivity) || sensitivity <= 0.0)
                sensitivity = 1.0;
        }
        double mapped = std::pow(sensitivity, -0.25);
        if (!std::isfinite(mapped))
            mapped = 1.0;
        mapped = std::round(std::clamp(mapped, 0.05, 2.0) * 100.0) / 100.0;
        if (!aimbot.contains("smoothness"))
            aimbot["smoothness"] = json::Value(mapped);
        aimbot.erase("sensitivity");
    }
    const json::Value* current = aimbot.find("smoothness");
    const bool valid = current && current->isNumber() && std::isfinite(current->asDouble());
    if (!valid) {
        aimbot["smoothness"] = json::Value(1.0);
    } else {
        const double n = current->asDouble();
        const double clamped = std::clamp(n, 0.05, 2.0);
        if (clamped != n)
            aimbot["smoothness"] = json::Value(clamped);
    }
    aimbot.erase("silent_fov");
}

std::vector<std::pair<std::string, std::vector<int>>> Data::toggles() const {
    std::vector<std::pair<std::string, std::vector<int>>> out;
    const auto& root = rootOf(*this);

    for (const auto& [name, section] : root.items()) {
        if (!section.isObject())
            continue;
        std::vector<int> codes;
        if (parse(section.at("toggle"), codes, false) && !codes.empty())
            out.emplace_back(name, std::move(codes));
    }

    return out;
}

Data parse(const std::string& text) {
    json::Value root;
    if (!json::parse(text, root) || !root.isObject())
        return {};

    migrateWhitelist(root);
    migrateDesync(root);

    if (json::Value* chams = root.find("chams"); chams && chams->isObject()) {
        migrateColor(*chams);
        for (const char* key : {"solid_fill", "solid_opacity", "solid_color", "friendcheck", "humanoids", "allow_localplayer", "allow_localplayer_team", "mode"})
            chams->erase(key);
        if (json::Value* style = chams->find("style"); style && style->isNumber())
            *style = json::Value(style->asInt() == 1 ? "Wireframe" : "Ghost");
        if (!chams->contains("enabled")) (*chams)["enabled"] = json::Value(false);
        if (!chams->contains("style")) (*chams)["style"] = json::Value("Ghost");
        if (!chams->contains("color")) (*chams)["color"] = json::Value("Green");
        json::Value* type = chams->find("type");
        if (type && type->isNumber())
            *type = json::Value(type->asInt() == 1 ? "Simple Wireframe" : "Ghost");
        if (!type)
            (*chams)["type"] = json::Value(chams->at("style").asString() == "Wireframe" ? "Simple Wireframe" : "Ghost");
    }

    if (json::Value* esp = root.find("esp"); esp && esp->isObject()) {
        if (!esp->contains("box")) (*esp)["box"] = json::Value(true);
        if (!esp->contains("skeleton")) (*esp)["skeleton"] = json::Value(false);
        if (!esp->contains("tracers")) (*esp)["tracers"] = json::Value(false);
        if (!esp->contains("tracer_origin")) (*esp)["tracer_origin"] = json::Value("Torso");
        const json::Value oldMode = esp->at("mode");
        if (!esp->contains("style"))
            (*esp)["style"] = json::Value(oldMode.isString() && oldMode.asString() == "Engine_Chams" ? "Engine_Chams" : "2D_Box");
        if (esp->at("style").isString() && esp->at("style").asString() == "Camera")
            (*esp)["style"] = json::Value("2D_Camera");
        esp->erase("mode");
    }

    if (json::Value* aimbot = root.find("aimbot"); aimbot && aimbot->isObject()) {
        migrateAimbot(*aimbot);
    }

    if (json::Value* radar = root.find("radar"); radar && radar->isObject()) {
        if (!radar->contains("shape")) (*radar)["shape"] = json::Value("Square");
        if (!radar->contains("player_glow")) (*radar)["player_glow"] = json::Value(true);
        if (!radar->contains("allow_localplayer_team")) (*radar)["allow_localplayer_team"] = json::Value(false);
        if (!radar->contains("set_roof_opacity")) (*radar)["set_roof_opacity"] = json::Value(true);
        if (!radar->contains("roof_opacity")) (*radar)["roof_opacity"] = json::Value(20);
        if (!radar->contains("humanoids")) (*radar)["humanoids"] = json::Value(false);
        json::Value* display = radar->find("target_display");
        if (!display)
            (*radar)["target_display"] = json::Value("3D_Parts");
        else if (display->isString() && display->asString() == "2D Dot")
            *display = json::Value("2D_Dot");
        else if (display->isString() && display->asString() == "3D Parts")
            *display = json::Value("3D_Parts");
        radar->erase("outlines");
        radar->erase("fill_transparency");
        radar->erase("color");
    }

    if (!root.find("pftracers")) {
        json::Value section = json::Value::object();
        section["enabled"] = json::Value(false);
        section["style"] = json::Value("Rainbow");
        section["fade_time"] = json::Value(3.0);
        section["thickness"] = json::Value(2.0);
        section["segments"] = json::Value(5);
        section["primary_color"] = json::Value("#ff0040");
        section["secondary_color"] = json::Value("#70001a");
        root["pftracers"] = std::move(section);
    }

    if (json::Value* whitelist = root.find("whitelist"); whitelist && whitelist->isObject())
        whitelist->erase("radar");

    for (const auto& [group, section] : root.items()) {
        (void)group;
        if (!section.isObject())
            return {};
        for (const auto& [key, item] : section.items()) {
            (void)key;
            if (item.isArray()) {
                for (const auto& entry : item.elements())
                    if (!entry.isString())
                        return {};
                continue;
            }
            if (!item.isString() && !item.isBool() && !item.isNumber())
                return {};
            if (item.isNumber() && !std::isfinite(item.asDouble()))
                return {};
        }
    }

    return keep(std::move(root));
}

bool readSettings(const Data& data, const std::string& group, std::string& json) {
    const auto& section = sectionOf(data, group.c_str());
    if (!section.isObject())
        return false;
    json = section.dump();
    return true;
}

bool readSettings(const Data& data, std::string& json) {
    const auto& root = rootOf(data);
    if (!root.isObject())
        return false;
    json = root.dump(2, true);
    return true;
}

bool updateSettings(Data& data, const std::string& group, const std::string& json) {
    const json::Value& rootRef = rootOf(data);
    const json::Value* oldPtr = rootRef.find(group);
    if (!oldPtr || !oldPtr->isObject())
        return false;

    json::Value patch;
    if (!json::parse(json, patch) || !patch.isObject())
        return false;

    json::Value section = *oldPtr;
    for (const auto& [key, afterIn] : patch.items()) {
        const json::Value* beforePtr = section.find(key);
        if (!beforePtr)
            return false;

        const json::Value before = *beforePtr;
        json::Value after = afterIn;
        bool valid = false;

        if (group == "chams" && key == "style" && before.isString() && after.isNumber()) {
            double n = after.asDouble();
            valid = n == 0 || n == 1;
            if (valid) after = json::Value(n == 1 ? "Wireframe" : "Ghost");
        } else if (bindable(group, key)) {
            std::vector<int> codes;
            valid = !after.isBool() && parse(after, codes, key == "trigger");
        } else if (group == "aimbot" && key == "smoothness") {
            valid = after.isNumber();
            double n = valid ? after.asDouble() : 0;
            valid = valid && std::isfinite(n) && n >= 0.05 && n <= 2.0;
            after = json::Value(n);
        } else if (before.isBool()) {
            valid = after.isBool();
        } else if (before.isNumber()) {
            // These tracer fields stay floats even when a saved whole number
            // (like 3) was loaded as an integer.
            bool tracerFloat = group == "pftracers" && (key == "fade_time" || key == "thickness");
            valid = after.isNumber();
            double n = valid ? after.asDouble() : 0;
            valid = valid && std::isfinite(n);
            if (tracerFloat || !before.isInteger()) {
                valid = valid && std::abs(n) <= static_cast<double>(std::numeric_limits<float>::max());
                if (group == "radar" && key == "roof_opacity")
                    valid = valid && n >= 0 && n <= 100;
                if (group == "hitsounds" && key == "volume")
                    valid = valid && n >= 0 && n <= 100;
                if (group == "pfmods" && key == "aimwalkspeed_mult")
                    valid = valid && n >= 1.0 && n <= 4.0;
                if (group == "pftracers" && key == "fade_time")
                    valid = valid && n >= 0.1 && n <= 10.0;
                if (group == "pftracers" && key == "thickness")
                    valid = valid && n >= 0.5 && n <= 10.0;
                after = json::Value(n);
            } else {
                valid = valid && n == std::trunc(n) &&
                    n >= std::numeric_limits<int>::min() &&
                    n <= std::numeric_limits<int>::max();
                if (group == "hitsounds" && key == "volume")
                    valid = valid && n >= 0 && n <= 100;
                if (group == "pftracers" && key == "segments")
                    valid = valid && n >= 1 && n <= 100;
                if (valid) after = json::Value(static_cast<int>(n));
            }
        } else if (before.isString()) {
            valid = after.isString();
            const std::string& value = after.asString();
            if (valid && group == "aimbot" && key == "mode")
                valid = value == "Camera" || value == "Mouse" || value == "Silent" || value == "SilentGrab" || value == "PhantomSilent";
            if (valid && group == "aimbot" && key == "closest_to")
                valid = value == "Player" || value == "Mouse" || value == "Hybrid";
            if (valid && group == "aimbot" && key == "activation")
                valid = value == "Hold" || value == "Toggle" || value == "Always";
            if (valid && group == "esp" && key == "style")
                valid = value == "2D_Box" || value == "3D_Box" || value == "2D_Camera" || value == "Engine_Chams";
            if (valid && group == "chams" && key == "type")
                valid = value == "Default" || value == "Ghost" || value == "Simple Wireframe" || value == "Colored Frame" || value == "Colored" || value == "Smoke No Shadow" || value == "Smoke" || value == "Invisible";
            if (valid && group == "esp" && key == "tracer_origin")
                valid = value == "Torso" || value == "Camera" || value == "Mouse";
            if (valid && group == "radar" && key == "shape")
                valid = value == "Square" || value == "Circle";
            if (valid && group == "radar" && key == "target_display")
                valid = value == "2D_Dot" || value == "3D_Parts";
            if (valid && group == "chams" && key == "style")
                valid = value == "Wireframe" || value == "Ghost";
            if (valid && group == "chams" && key == "color")
                valid = value == "Red" || value == "Green" || value == "Yellow" || value == "Blue" || value == "Pink" || value == "Cyan" || value == "Normal";
            if (valid && group == "btools" && key == "tool")
                valid = value == "Hammer" || value == "Grab" || value == "Clone";
            if (valid && group == "hitsounds" && key == "mode")
                valid = value == "Damage" || value == "Shoot";
            if (valid && group == "pfmods" && key == "crosshair")
                valid = value == "Off" || value == "Small" || value == "No Crosshair";
            if (valid && group == "pftracers" && key == "style")
                valid = value == "Solid" || value == "Neon" || value == "Pulse" || value == "Rainbow" || value == "Flicker" || value == "Rope";
            if (valid && group == "pftracers" && (key == "primary_color" || key == "secondary_color"))
                valid = hexColor(value);
            if (valid && group == "fisch" && key == "shake_method")
                valid = value == "Enter spam" || value == "Click" || value == "Both" || value == "Value your client sends";
            if (valid && group == "fisch" && key == "reel_mode")
                valid = value == "Space (default)" || value == "Click box";
            if (valid && group == "fisch" && key == "pinion_style")
                valid = value == "Perfect catch" || value == "Notes";
            if (valid && group == "fisch" && key == "appraise_until")
                valid = value == "Mutation" || value == "Weight";
            if (valid && group == "fisch" && key == "rod_slot")
                valid = value.size() == 1 && value[0] >= '1' && value[0] <= '9';
            if (valid && group == "fisch" && (key == "appraise_mutation" || key == "tp_island" || key == "tp_point" || key == "tp_spot" || key == "tp_npc" || key == "appraise_weight" || key == "tp_gps" || key == "custom_name"))
                valid = json::utf16Length(value) <= 96;
            if (valid && group == "hitsounds" && key == "sound")
                valid = soundName(value);
            Range bounds;
            if (valid && rangeValue(before.asString(), bounds))
                valid = rangeValue(value, bounds);
        } else if (before.isArray()) {
            valid = after.isArray();
            if (valid) {
                for (const auto& item : after.elements()) {
                    if (!item.isString()) {
                        valid = false;
                        break;
                    }
                }
            }
        }

        if (!valid)
            return false;

        section[key] = std::move(after);
    }

    json::Value root = rootRef;
    root[group] = std::move(section);
    data = keep(std::move(root));
    return true;
}

std::atomic<uint64_t> State::nextId{0};

State::State(const Data& defaults)
    : initial(defaults), values(defaults), id(nextId.fetch_add(1, std::memory_order_relaxed) + 1) {}

Data State::current() const {
    std::lock_guard hold(lock);
    return values;
}

Data State::defaults() const {
    return initial;
}

bool State::update(const std::string& group, const std::string& json) {
    std::lock_guard hold(lock);
    if (!updateSettings(values, group, json))
        return false;
    version.fetch_add(1, std::memory_order_relaxed);
    if (group != "whitelist")
        return true;

    json::Value patch;
    if (!json::parse(json, patch) || !patch.isObject())
        return true;

    json::Value shared = json::Value::object();
    for (const char* name : {"aimbot", "esp", "hitboxexpander"}) {
        std::string toggle = std::string(name) + "_universal";
        if (patch.contains(name) && rootOf(values).at("whitelist").at(toggle).asBool())
            shared[name] = patch.at(name);
    }
    if (shared.size()) {
        const bool ok = updateSettings(values, group, shared.dump());
        if (ok)
            version.fetch_add(1, std::memory_order_relaxed);
        return ok;
    }
    return true;
}

bool State::load(const std::string& json) {
    json::Value root;
    if (!json::parse(json, root) || !root.isObject())
        return false;

    std::lock_guard hold(lock);
    Data next = values;

    json::Value normalized = root;
    migrateWhitelist(normalized);
    migrateDesync(normalized);

    if (const json::Value* chams = root.find("chams"); chams && chams->isObject()) {
        json::Value copy = *chams;
        migrateColor(copy);
        for (const char* key : {"mode", "solid_fill", "solid_opacity", "solid_color", "friendcheck", "humanoids", "allow_localplayer", "allow_localplayer_team"})
            copy.erase(key);
        if (json::Value* style = copy.find("style"); style && style->isNumber())
            *style = json::Value(style->asInt() == 1 ? "Wireframe" : "Ghost");
        if (!copy.contains("enabled")) copy["enabled"] = json::Value(false);
        if (!copy.contains("style")) copy["style"] = json::Value("Ghost");
        if (!copy.contains("color")) copy["color"] = json::Value("Green");
        json::Value* type = copy.find("type");
        if (type && type->isNumber())
            *type = json::Value(type->asInt() == 1 ? "Simple Wireframe" : "Ghost");
        if (!type)
            copy["type"] = json::Value(copy.at("style").asString() == "Wireframe" ? "Simple Wireframe" : "Ghost");
        normalized["chams"] = std::move(copy);
    }

    if (const json::Value* esp = root.find("esp"); esp && esp->isObject()) {
        json::Value copy = *esp;
        if (!copy.contains("box")) copy["box"] = json::Value(true);
        const json::Value oldMode = copy.at("mode");
        if (!copy.contains("style"))
            copy["style"] = json::Value(oldMode.isString() && oldMode.asString() == "Engine_Chams" ? "Engine_Chams" : "2D_Box");
        if (copy.at("style").isString() && copy.at("style").asString() == "Camera")
            copy["style"] = json::Value("2D_Camera");
        copy.erase("mode");
        normalized["esp"] = std::move(copy);
    }

    if (const json::Value* aimbot = root.find("aimbot"); aimbot && aimbot->isObject()) {
        json::Value copy = *aimbot;
        migrateAimbot(copy);
        normalized["aimbot"] = std::move(copy);
    }

    if (const json::Value* whitelist = root.find("whitelist"); whitelist && whitelist->isObject()) {
        json::Value copy = *whitelist;
        copy.erase("radar");
        normalized["whitelist"] = std::move(copy);
    }

    for (const auto& [name, section] : normalized.items()) {
        if (!section.isObject())
            return false;
        if (!updateSettings(next, name, section.dump()))
            return false;
    }

    values = std::move(next);
    version.fetch_add(1, std::memory_order_relaxed);
    return true;
}

bool State::toggle(const std::string& group) {
    std::lock_guard hold(lock);
    bool enabled = values.boolean(group.c_str(), "enabled");
    auto json = enabled ? R"({"enabled":false})" : R"({"enabled":true})";

    const bool ok = updateSettings(values, group, json);
    if (ok)
        version.fetch_add(1, std::memory_order_relaxed);
    return ok;
}

}
