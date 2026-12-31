#include "dm.hpp"
#include "json.hpp"
#include <mutex>
#include <unordered_map>

namespace api {

static std::string gameName(uint64_t universe) {
    static std::mutex lock;
    static std::unordered_map<uint64_t, std::string> names;
    std::lock_guard hold(lock);

    auto found = names.find(universe);
    if (found != names.end())
        return found->second;

    auto response = script::http::request("GET", "https://games.roblox.com/v1/games?universeIds=" + std::to_string(universe), {}, {});
    if (!response.ok)
        return {};

    json::Value root;
    if (!json::parse(response.body, root))
        return {};

    const auto& games = root.at("data");
    const auto& game = games.at(0);
    const auto& name = game.at("name");
    if (!games.isArray() || !game.isObject() || !name.isString() || name.asString().empty())
        return {};

    auto value = json::utf8(name.asString());
    names[universe] = value;
    return value;
}

static std::string gameIcon(uint64_t universe) {
    static std::mutex lock;
    static std::unordered_map<uint64_t, std::string> icons;
    std::lock_guard hold(lock);

    auto found = icons.find(universe);
    if (found != icons.end())
        return found->second;

    auto response = script::http::request("GET", "https://thumbnails.roblox.com/v1/games/icons?universeIds=" + std::to_string(universe) + "&size=150x150&format=Png&isCircular=false", {}, {});
    if (!response.ok)
        return {};

    json::Value root;
    if (!json::parse(response.body, root))
        return {};

    const auto& list = root.at("data");
    const auto& item = list.at(0);
    const auto& url = item.at("imageUrl");
    if (!list.isArray() || !item.isObject() || !url.isString() || url.asString().empty())
        return {};

    auto value = json::utf8(url.asString());
    icons[universe] = value;
    return value;
}

std::pair<int, std::string> placeRequest(const std::string& method, const std::string& path) {
    if (method != "GET" || path != "place")
        return {method != "GET" ? 405 : 404, {}};

    uint64_t place = 0;
    if (ready()) {
        auto game = current()->game.load();
        if (game)
            place = datamodel::placeId(game);
    }
    return {200, "{\"placeId\":" + std::to_string(place) + "}"};
}

std::pair<int, std::string> gameRequest(const std::string& method, const std::string& path) {
    if (method != "GET")
        return {405, {}};
    if (path != "game" || !ready())
        return {503, {}};

    auto game = current()->game.load();
    auto place = datamodel::placeId(game);
    auto universe = datamodel::gameId(game);
    if (!place || !universe)
        return {503, {}};

    auto name = gameName(universe);
    auto icon = gameIcon(universe);

    json::Value info = json::Value::object();
    info["placeId"] = json::Value(place);
    info["universeId"] = json::Value(universe);
    info["name"] = json::Value(name);
    info["icon"] = json::Value(icon);
    return {200, info.dump()};
}

}
