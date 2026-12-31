#include "dm.hpp"
#include "json.hpp"
#include <algorithm>

namespace api {

void loadHeadshots(Client* client, const std::vector<PlayerInfo>& players, uint64_t epoch) {
    std::vector<int64_t> missing;

    {
        std::lock_guard hold(client->playersLock);

        for (const auto& player : players) {
            if (player.id > 0 && !client->headshots.contains(player.id))
                missing.push_back(player.id);
        }
    }

    for (size_t start = 0; start < missing.size(); start += 100) {
        std::string ids;

        for (size_t i = start; i < std::min(start + 100, missing.size()); ++i) {
            if (!ids.empty())
                ids += ',';

            ids += std::to_string(missing[i]);
        }

        auto url = "https://thumbnails.roblox.com/v1/users/avatar-headshot?userIds=" + ids + "&size=48x48&format=Png&isCircular=false";
        auto response = script::http::request("GET", url, {}, {});

        if (!response.ok)
            continue;

        json::Value root;
        if (!json::parse(response.body, root))
            continue;

        const auto& list = root.at("data");
        if (!list.isArray() || client->epoch != epoch)
            continue;

        std::lock_guard hold(client->playersLock);

        for (const auto& item : list.elements()) {
            if (!item.isObject())
                continue;
            const auto& id = item.at("targetId");
            const auto& image = item.at("imageUrl");

            if ((id.isNumber() || id.isBool()) && image.isString())
                client->headshots[id.asInt64()] = image.asString();
        }
    }
}

}
