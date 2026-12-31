#include "dm.hpp"
#include "fisch.hpp"
#include "world.hpp"
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// Fisch world / custom teleports and the fisch/* HTTP routes.
namespace fisch {
namespace teleport {

namespace {

constexpr double kMaxCoord = 1.0e6;
constexpr size_t kMaxName = 32;

struct Custom {
    std::string name;
    float x = 0;
    float y = 0;
    float z = 0;
};

std::mutex customLock;

bool finitePos(float x, float y, float z) {
    return std::isfinite(x) && std::isfinite(y) && std::isfinite(z) &&
        std::abs(x) <= kMaxCoord && std::abs(y) <= kMaxCoord && std::abs(z) <= kMaxCoord;
}

// Same rule as the script's sanitizeName: keep letters, digits, space, _ and -,
// trim spaces, cut to 32 characters.
std::string sanitize(const std::string& value) {
    std::string out;
    out.reserve(std::min(value.size(), kMaxName));
    for (unsigned char c : value) {
        if (std::isalnum(c) || c == ' ' || c == '_' || c == '-')
            out.push_back(static_cast<char>(c));
    }

    size_t begin = out.find_first_not_of(' ');
    if (begin == std::string::npos)
        return {};
    size_t end = out.find_last_not_of(' ');
    out = out.substr(begin, end - begin + 1);

    if (out.size() > kMaxName) {
        out.resize(kMaxName);
        end = out.find_last_not_of(' ');
        if (end == std::string::npos)
            return {};
        out.resize(end + 1);
    }
    return out;
}

std::string customFile() {
    const char* home = std::getenv("HOME");
    if (!home || !*home)
        return {};
    return std::string(home) + "/Documents/Ardvark/External/Configs/fisch_custom_tp.txt";
}

std::string trim(const std::string& value) {
    size_t begin = value.find_first_not_of(" \t\r\n");
    if (begin == std::string::npos)
        return {};
    size_t end = value.find_last_not_of(" \t\r\n");
    return value.substr(begin, end - begin + 1);
}

std::vector<std::string> split(const std::string& value, char separator) {
    std::vector<std::string> out;
    size_t start = 0;
    while (true) {
        size_t at = value.find(separator, start);
        if (at == std::string::npos) {
            out.push_back(value.substr(start));
            break;
        }
        out.push_back(value.substr(start, at - start));
        start = at + 1;
    }
    return out;
}

bool parseCoord(const std::string& text, float& out) {
    auto token = trim(text);
    if (token.empty())
        return false;
    char* end = nullptr;
    double value = std::strtod(token.c_str(), &end);
    if (!end || *end != 0 || !std::isfinite(value) || std::abs(value) > kMaxCoord)
        return false;
    out = static_cast<float>(value);
    return true;
}

// File lines: "name,x,y,z" (also accepts the script's "name=x,y,z").
std::vector<Custom> loadLocked() {
    std::vector<Custom> out;
    auto path = customFile();
    if (path.empty())
        return out;

    std::ifstream file(path);
    if (!file.is_open())
        return out;

    std::string line;
    while (std::getline(file, line)) {
        line = trim(line);
        if (line.empty())
            continue;

        std::string name;
        std::vector<std::string> parts;
        auto eq = line.find('=');
        if (eq != std::string::npos) {
            name = line.substr(0, eq);
            parts = split(line.substr(eq + 1), ',');
        } else {
            parts = split(line, ',');
            if (parts.size() < 4)
                continue;
            name = parts.front();
            parts.erase(parts.begin());
        }
        if (parts.size() != 3)
            continue;

        Custom entry;
        entry.name = sanitize(name);
        if (entry.name.empty())
            continue;
        if (!parseCoord(parts[0], entry.x) || !parseCoord(parts[1], entry.y) || !parseCoord(parts[2], entry.z))
            continue;
        out.push_back(std::move(entry));
    }
    return out;
}

bool saveLocked(const std::vector<Custom>& list) {
    auto path = customFile();
    if (path.empty())
        return false;

    std::error_code ec;
    auto parent = std::filesystem::path(path).parent_path();
    if (!parent.empty())
        std::filesystem::create_directories(parent, ec);

    std::ofstream file(path, std::ios::trunc);
    if (!file.is_open())
        return false;

    char buffer[64];
    for (size_t i = 0; i < list.size(); ++i) {
        if (i)
            file << '\n';
        file << list[i].name;
        std::snprintf(buffer, sizeof(buffer), ",%.9g,%.9g,%.9g", list[i].x, list[i].y, list[i].z);
        file << buffer;
    }
    return file.good();
}

bool findLocked(const std::vector<Custom>& list, const std::string& name, Custom& out) {
    for (const auto& entry : list) {
        if (entry.name == name) {
            out = entry;
            return true;
        }
    }
    return false;
}

// The script blocks teleports while the reel ScreenGui is enabled.
bool reeling() {
    auto pg = fisch::playerGui();
    if (!memory::valid(pg))
        return false;
    auto gui = fisch::findChild(pg, "reel");
    if (!memory::valid(gui))
        return false;
    bool on = false;
    return fisch::prop::enabled(gui, on) && on;
}

bool saveCurrentImpl(const std::string& rawName) {
    auto name = sanitize(rawName);
    if (name.empty())
        return false;

    visual::Vec3 pos{};
    if (!fisch::rootPos(pos) || !finitePos(pos.x, pos.y, pos.z))
        return false;

    std::lock_guard lock(customLock);
    auto list = loadLocked();
    bool replaced = false;
    for (auto& entry : list) {
        if (entry.name == name) {
            entry.x = pos.x;
            entry.y = pos.y;
            entry.z = pos.z;
            replaced = true;
            break;
        }
    }
    if (!replaced)
        list.push_back(Custom{name, pos.x, pos.y, pos.z});
    return saveLocked(list);
}

std::string escape(const std::string& value) {
    std::string out;
    out.reserve(value.size() + 8);
    for (unsigned char c : value) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buffer[8];
                    std::snprintf(buffer, sizeof(buffer), "\\u%04x", c);
                    out += buffer;
                } else {
                    out.push_back(static_cast<char>(c));
                }
        }
    }
    return out;
}

// Pull a string field out of a flat JSON object body, e.g. {"category":"island"}.
bool jsonString(const std::string& body, const char* key, std::string& out) {
    std::string needle = std::string("\"") + key + "\"";
    size_t at = body.find(needle);
    while (at != std::string::npos) {
        size_t slashes = 0;
        for (size_t i = at; i > 0 && body[i - 1] == '\\'; --i)
            ++slashes;
        if (slashes % 2 == 0)
            break;
        at = body.find(needle, at + 1);
    }
    if (at == std::string::npos)
        return false;

    size_t i = at + needle.size();
    while (i < body.size() && std::isspace(static_cast<unsigned char>(body[i])))
        ++i;
    if (i >= body.size() || body[i] != ':')
        return false;
    ++i;
    while (i < body.size() && std::isspace(static_cast<unsigned char>(body[i])))
        ++i;
    if (i >= body.size() || body[i] != '"')
        return false;
    ++i;

    std::string result;
    while (i < body.size()) {
        char c = body[i++];
        if (c == '"') {
            out = std::move(result);
            return true;
        }
        if (c != '\\') {
            result.push_back(c);
            continue;
        }
        if (i >= body.size())
            return false;
        char esc = body[i++];
        switch (esc) {
            case '"': result.push_back('"'); break;
            case '\\': result.push_back('\\'); break;
            case '/': result.push_back('/'); break;
            case 'b': result.push_back('\b'); break;
            case 'f': result.push_back('\f'); break;
            case 'n': result.push_back('\n'); break;
            case 'r': result.push_back('\r'); break;
            case 't': result.push_back('\t'); break;
            case 'u': {
                if (i + 4 > body.size())
                    return false;
                unsigned code = 0;
                for (int k = 0; k < 4; ++k) {
                    char h = body[i++];
                    code <<= 4;
                    if (h >= '0' && h <= '9') code |= static_cast<unsigned>(h - '0');
                    else if (h >= 'a' && h <= 'f') code |= static_cast<unsigned>(h - 'a' + 10);
                    else if (h >= 'A' && h <= 'F') code |= static_cast<unsigned>(h - 'A' + 10);
                    else return false;
                }
                if (code < 0x80) {
                    result.push_back(static_cast<char>(code));
                } else if (code < 0x800) {
                    result.push_back(static_cast<char>(0xC0 | (code >> 6)));
                    result.push_back(static_cast<char>(0x80 | (code & 0x3F)));
                } else {
                    result.push_back(static_cast<char>(0xE0 | (code >> 12)));
                    result.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
                    result.push_back(static_cast<char>(0x80 | (code & 0x3F)));
                }
                break;
            }
            default:
                return false;
        }
    }
    return false;
}

// Same token rule as the script's string.gmatch(text, "[-+]?%d+%.?%d*").
bool parseGps(const std::string& text, float& x, float& y, float& z) {
    std::vector<double> nums;
    size_t i = 0;
    const size_t n = text.size();
    while (i < n && nums.size() < 3) {
        unsigned char c = static_cast<unsigned char>(text[i]);
        bool start = std::isdigit(c) ||
            ((c == '+' || c == '-') && i + 1 < n && std::isdigit(static_cast<unsigned char>(text[i + 1])));
        if (!start) {
            ++i;
            continue;
        }
        size_t begin = i;
        if (c == '+' || c == '-')
            ++i;
        while (i < n && std::isdigit(static_cast<unsigned char>(text[i])))
            ++i;
        if (i < n && text[i] == '.') {
            ++i;
            while (i < n && std::isdigit(static_cast<unsigned char>(text[i])))
                ++i;
        }
        auto token = text.substr(begin, i - begin);
        char* end = nullptr;
        double value = std::strtod(token.c_str(), &end);
        if (end && *end == 0 && std::isfinite(value))
            nums.push_back(value);
    }
    if (nums.size() < 3)
        return false;
    x = static_cast<float>(nums[0]);
    y = static_cast<float>(nums[1]);
    z = static_cast<float>(nums[2]);
    return finitePos(x, y, z);
}

} // namespace

// Move the local character to (x, y, z) + 3 studs up, like the script's goTo.
// Applies the position through Roblox's CFrame setter (tasks::moveTo) and
// falls back to a raw primitive position write when the setter is unavailable.
// The move is re-applied about 30 times per second for up to one second so a
// single missed write does not leave the teleport unfinished. Stops early once
// the root part is confirmed near the destination on two consecutive reads.
bool go(float x, float y, float z) {
    constexpr float kArriveRadius = 5.0f;
    constexpr float kFinalRadius = 15.0f;
    constexpr auto kRetryWindow = std::chrono::milliseconds(1000);
    constexpr auto kRetryDelay = std::chrono::milliseconds(25);

    if (!finitePos(x, y, z) || !fisch::inPlace())
        return false;
    if (reeling())
        return false;

    auto resolveRoot = [&]() -> uintptr_t {
        auto current = localplayer::get();
        uintptr_t part = memory::valid(current.hrp) ? current.hrp : 0;
        if (!memory::valid(part) && memory::valid(current.character))
            part = instance::findFirstChild(current.character, "HumanoidRootPart");
        return memory::valid(part) ? part : 0;
    };

    uintptr_t root = resolveRoot();
    if (!memory::valid(root))
        return false;

    visual::Vec3 dest{x, y + 3.0f, z};

    auto nearby = [&](uintptr_t part, float radius, bool& readable) -> bool {
        readable = false;
        basepart::Data data{};
        if (!memory::valid(part) || !basepart::read(part, data, 1000.0f))
            return false;
        if (!std::isfinite(data.pos.x) || !std::isfinite(data.pos.y) || !std::isfinite(data.pos.z))
            return false;
        readable = true;
        float dx = data.pos.x - dest.x;
        float dy = data.pos.y - dest.y;
        float dz = data.pos.z - dest.z;
        return std::sqrt(dx * dx + dy * dy + dz * dz) <= radius;
    };

    const auto deadline = std::chrono::steady_clock::now() + kRetryWindow;
    bool issued = false;
    int nearStreak = 0;

    while (true) {
        if (!fisch::inPlace() || reeling())
            return false;

        root = resolveRoot();
        if (!memory::valid(root))
            return false;

        auto mover = localplayer::get();
        mover.hrp = root;
        mover.primitive = memory::read<uintptr_t>(root + Offsets::BasePart::Primitive);

        bool moved = false;
        if (memory::valid(mover.primitive)) {
            tasks::Frame frame{};
            // Keep the current facing: an all-zero rotation matrix resets the
            // character to identity (facing north) after the teleport.
            bool keepRotation = memory::read(mover.primitive + Offsets::Primitive::CFrame, frame.value, 9 * sizeof(float));
            if (keepRotation) {
                float total = 0.0f;
                for (int i = 0; i < 9; ++i) {
                    if (!std::isfinite(frame.value[i]))
                        keepRotation = false;
                    total += frame.value[i] * frame.value[i];
                }
                if (!(total > 0.5f && total < 3.5f))
                    keepRotation = false;
            }
            if (!keepRotation) {
                frame.value[0] = 1.0f;
                frame.value[4] = 1.0f;
                frame.value[8] = 1.0f;
            }
            frame.value[9] = dest.x;
            frame.value[10] = dest.y;
            frame.value[11] = dest.z;
            moved = tasks::moveTo(mover, frame);
        }
        if (!moved)
            moved = basepart::setPosition(root, dest);
        if (moved)
            issued = true;

        bool readable = false;
        if (nearby(root, kArriveRadius, readable)) {
            if (++nearStreak >= 2)
                return true;
        } else {
            nearStreak = 0;
        }

        if (std::chrono::steady_clock::now() >= deadline)
            break;

        std::this_thread::sleep_for(kRetryDelay);
    }

    bool readable = false;
    bool arrived = nearby(root, kFinalRadius, readable);
    if (readable)
        return arrived;
    return issued;
}

// Turn the local character to face (x, z) in place. The Fisch rod throws the
// bobber along the character's facing, not toward the camera.
bool turnTo(float x, float y, float z) {
    if (!finitePos(x, y, z) || !api::ready() || !fisch::inPlace())
        return false;

    auto current = localplayer::get();
    uintptr_t root = memory::valid(current.hrp) ? current.hrp : 0;
    if (!memory::valid(root) && memory::valid(current.character))
        root = instance::findFirstChild(current.character, "HumanoidRootPart");
    if (!memory::valid(root))
        return false;
    uintptr_t primitive = memory::read<uintptr_t>(root + Offsets::BasePart::Primitive);
    if (!memory::valid(primitive))
        return false;

    float now[12]{};
    if (!memory::read(primitive + Offsets::Primitive::CFrame, now, sizeof(now)))
        return false;
    for (float value : now) {
        if (!std::isfinite(value))
            return false;
    }
    float fx = x - now[9];
    float fz = z - now[11];
    float length = std::sqrt(fx * fx + fz * fz);
    if (length < 0.05f)
        return false;
    fx /= length;
    fz /= length;

    // CFrame block layout matches the camera write in autofish.cpp:
    // {right.x, up.x, back.x, right.y, up.y, back.y, right.z, up.z, back.z}.
    tasks::Frame frame{};
    frame.value[0] = -fz;
    frame.value[1] = 0.0f;
    frame.value[2] = -fx;
    frame.value[3] = 0.0f;
    frame.value[4] = 1.0f;
    frame.value[5] = 0.0f;
    frame.value[6] = fx;
    frame.value[7] = 0.0f;
    frame.value[8] = -fz;
    frame.value[9] = now[9];
    frame.value[10] = now[10];
    frame.value[11] = now[11];

    auto mover = current;
    mover.hrp = root;
    mover.primitive = primitive;
    return tasks::moveTo(mover, frame);
}

bool goTo(const std::string& category, const std::string& name) {
    if (category == "custom")
        return goCustom(name);

    const world::Spot* spot = nullptr;
    if (category == "island")
        spot = world::find(world::islands, world::islandsCount, name);
    else if (category == "point")
        spot = world::find(world::points, world::pointsCount, name);
    else if (category == "spot")
        spot = world::find(world::spots, world::spotsCount, name);
    else if (category == "npc")
        spot = world::find(world::npcs, world::npcsCount, name);
    if (!spot)
        return false;

    return go(spot->x, spot->y, spot->z);
}

void saveCurrent(const std::string& name) {
    saveCurrentImpl(name);
}

bool goCustom(const std::string& name) {
    auto clean = sanitize(name);
    if (clean.empty())
        return false;

    Custom entry;
    {
        std::lock_guard lock(customLock);
        auto list = loadLocked();
        if (!findLocked(list, clean, entry))
            return false;
    }
    return go(entry.x, entry.y, entry.z);
}

bool deleteCustom(const std::string& name) {
    auto clean = sanitize(name);
    if (clean.empty())
        return false;

    std::lock_guard lock(customLock);
    auto list = loadLocked();
    auto before = list.size();
    list.erase(std::remove_if(list.begin(), list.end(), [&](const Custom& entry) {
        return entry.name == clean;
    }), list.end());
    if (list.size() == before)
        return false;
    return saveLocked(list);
}

} // namespace teleport

// Route handler called from api.mm for every "fisch/*" request.
// The 3-argument overload needs the request body for {"category":...} and
// {"name":...}. api.mm must call fisch::request(method, path, body) and
// fisch.hpp must declare it (see report).
std::pair<int, std::string> request(const std::string& method, const std::string& path, const std::string& body);

std::pair<int, std::string> request(const std::string& method, const std::string& path) {
    return request(method, path, std::string{});
}

std::pair<int, std::string> request(const std::string& method, const std::string& path, const std::string& body) {
    if (path == "fisch/teleport") {
        if (method != "POST")
            return {405, {}};

        std::string category;
        if (!teleport::jsonString(body, "category", category) || category.empty())
            return {400, "{\"error\":\"category required\"}"};
        if (category != "island" && category != "point" && category != "spot" && category != "npc" &&
            category != "gps" && category != "custom")
            return {400, "{\"error\":\"unknown category\"}"};

        if (!api::ready() || !fisch::inPlace())
            return {409, "{\"error\":\"not in a fisch place\"}"};

        const auto& cfg = config::current().fisch;
        float x = 0, y = 0, z = 0;

        if (category == "gps") {
            if (!teleport::parseGps(cfg.tpGps, x, y, z))
                return {400, "{\"error\":\"gps needs x, y, z\"}"};
        } else if (category == "custom") {
            auto clean = teleport::sanitize(cfg.customName);
            if (clean.empty())
                return {400, "{\"error\":\"name needed\"}"};
            teleport::Custom entry;
            {
                std::lock_guard lock(teleport::customLock);
                auto list = teleport::loadLocked();
                if (!teleport::findLocked(list, clean, entry))
                    return {404, "{\"error\":\"location not found\"}"};
            }
            x = entry.x;
            y = entry.y;
            z = entry.z;
        } else {
            const world::Spot* spot = nullptr;
            if (category == "island")
                spot = world::find(world::islands, world::islandsCount, cfg.tpIsland);
            else if (category == "point")
                spot = world::find(world::points, world::pointsCount, cfg.tpPoint);
            else if (category == "spot")
                spot = world::find(world::spots, world::spotsCount, cfg.tpSpot);
            else
                spot = world::find(world::npcs, world::npcsCount, cfg.tpNpc);
            if (!spot)
                return {404, "{\"error\":\"location not found\"}"};
            x = spot->x;
            y = spot->y;
            z = spot->z;
        }

        if (!teleport::go(x, y, z))
            return {409, "{\"error\":\"teleport unavailable\"}"};
        return {200, "{\"ok\":true}"};
    }

    if (path == "fisch/state") {
        if (method != "GET")
            return {405, {}};
        if (!api::ready())
            return {503, "{\"error\":\"not attached\"}"};

        auto fnum = [](float v) {
            char b[32];
            std::snprintf(b, sizeof(b), "%.2f", std::isfinite(v) ? v : 0.0f);
            return std::string(b);
        };
        auto flag = [](bool v) { return std::string(v ? "true" : "false"); };

        std::string out = "{\"autofish\":" + fisch::autofish::diag();
        out += ",\"reel\":" + fisch::reel::diag();
        out += ",\"input\":" + fisch::inputDiag();
        out += ",\"rodmodes\":{\"rhythm\":" + flag(fisch::rodmodes::rhythmActive());
        out += ",\"zodiac\":" + flag(fisch::rodmodes::zodiacOpen());
        out += ",\"tranquility\":" + flag(fisch::rodmodes::tranquilityRod()) + "}";
        {
            bool menuOk = false, menu = false;
            menuOk = localplayer::menuIsOpened(menu);
            out += ",\"focus\":{\"focused\":" + flag(fisch::focused()) + ",\"typing\":" + flag(fisch::typing());
            out += ",\"menuOk\":" + flag(menuOk) + ",\"menu\":" + flag(menu) + "}";
        }
        {
            visual::Vec3 root{};
            if (fisch::rootPos(root))
                out += ",\"root\":[" + fnum(root.x) + "," + fnum(root.y) + "," + fnum(root.z) + "]";
            double rod = 0.0;
            auto ch = fisch::character();
            auto tool = ch ? fisch::findChildOfClass(ch, "Tool") : 0;
            auto values = tool ? fisch::findChild(tool, "values") : 0;
            auto stateNode = values ? fisch::findChild(values, "state") : 0;
            if (stateNode && fisch::prop::number(stateNode, rod))
                out += ",\"rodState\":" + std::to_string(static_cast<int>(rod));
        }

        auto pg = fisch::playerGui();
        auto nodeInfo = [&](uintptr_t inst, const char* key) {
            std::string s = std::string("\"") + key + "\":";
            if (!inst) {
                return s + "null";
            }
            bool en = true, vis = true;
            bool hasEn = fisch::prop::enabled(inst, en);
            fisch::prop::visible(inst, vis);
            visual::Vec2 p{}, sz{};
            bool hp = fisch::prop::pos(inst, p);
            bool hs = fisch::prop::size(inst, sz);
            float sx = 0, sy = 0;
            bool hsc = fisch::prop::scale(inst, sx, sy);
            s += "{\"hasEnabled\":" + flag(hasEn) + ",\"enabled\":" + flag(en);
            s += ",\"visible\":" + flag(vis);
            s += ",\"hasPos\":" + flag(hp) + ",\"pos\":[" + fnum(p.x) + "," + fnum(p.y) + "]";
            s += ",\"hasSize\":" + flag(hs) + ",\"size\":[" + fnum(sz.x) + "," + fnum(sz.y) + "]";
            s += ",\"hasScale\":" + flag(hsc) + ",\"scale\":[" + fnum(sx) + "," + fnum(sy) + "]}";
            return s;
        };

        uintptr_t reelGui = pg ? fisch::findChild(pg, "reel") : 0;
        uintptr_t bar = reelGui ? fisch::findChild(reelGui, "bar") : 0;
        uintptr_t fish = bar ? fisch::findChild(bar, "fish") : 0;
        uintptr_t playerbar = bar ? fisch::findChild(bar, "playerbar") : 0;
        uintptr_t progress = bar ? fisch::findChild(bar, "progress") : 0;
        uintptr_t shakeGui = pg ? fisch::findChild(pg, "shakeui") : 0;
        if (!shakeGui && pg)
            shakeGui = fisch::findChild(pg, "shake");

        out += ",\"reelGui\":{" + nodeInfo(reelGui, "gui") + "," + nodeInfo(bar, "bar") + "," + nodeInfo(fish, "fish") + "," + nodeInfo(playerbar, "playerbar") + "," + nodeInfo(progress, "progress") + "}";
        out += ",\"shakeGui\":{" + nodeInfo(shakeGui, "gui") + "}";
        out += ",\"tool\":\"" + fisch::toolName() + "\"";
        out += "}";
        return {200, out};
    }

    if (path == "fisch/custom_save") {
        if (method != "POST")
            return {405, {}};
        if (!api::ready() || !fisch::inPlace())
            return {409, "{\"error\":\"not in a fisch place\"}"};

        std::string name;
        teleport::jsonString(body, "name", name);
        if (name.empty())
            name = config::current().fisch.customName;
        auto clean = teleport::sanitize(name);
        if (clean.empty())
            return {400, "{\"error\":\"name needed\"}"};
        if (!teleport::saveCurrentImpl(clean))
            return {409, "{\"error\":\"no character\"}"};
        return {200, "{\"ok\":true,\"name\":\"" + teleport::escape(clean) + "\"}"};
    }

    if (path == "fisch/custom_delete") {
        if (method != "POST")
            return {405, {}};
        if (!api::ready() || !fisch::inPlace())
            return {409, "{\"error\":\"not in a fisch place\"}"};

        std::string name;
        teleport::jsonString(body, "name", name);
        if (name.empty())
            name = config::current().fisch.customName;
        auto clean = teleport::sanitize(name);
        if (clean.empty())
            return {400, "{\"error\":\"name needed\"}"};
        if (!teleport::deleteCustom(clean))
            return {404, "{\"error\":\"not found\"}"};
        return {200, "{\"ok\":true}"};
    }

    if (path == "fisch/custom") {
        if (method != "GET")
            return {405, {}};

        std::vector<std::string> names;
        {
            std::lock_guard lock(teleport::customLock);
            for (const auto& entry : teleport::loadLocked())
                names.push_back(entry.name);
        }
        std::string out = "{\"names\":[";
        for (size_t i = 0; i < names.size(); ++i) {
            if (i)
                out += ',';
            out += '"' + teleport::escape(names[i]) + '"';
        }
        out += "]}";
        return {200, std::move(out)};
    }

    if (path == "fisch/reset_stats") {
        if (method != "POST")
            return {405, {}};
        autofish::resetStats();
        return {200, "{\"ok\":true}"};
    }

    return {404, {}};
}

} // namespace fisch
