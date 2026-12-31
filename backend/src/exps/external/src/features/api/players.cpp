#include "dm.hpp"
#include "json.hpp"
#include <cmath>

namespace api {

static std::pair<int, std::string> playerList() {
    if (!ready())
        return {503, {}};

    auto* client = current();
    auto epoch = client->epoch.load();
    std::vector<PlayerInfo> players;

    auto local = localplayer::get();
    visual::Vec3 localPos{};
    bool gotLocal = memory::valid(local.primitive) &&
        memory::read(local.primitive + Offsets::Primitive::Position, &localPos, sizeof(localPos)) &&
        std::isfinite(localPos.x) && std::isfinite(localPos.y) && std::isfinite(localPos.z);

    auto distanceTo = [&](uintptr_t player, bool isLocal) -> double {
        if (isLocal)
            return gotLocal ? 0.0 : -1.0;
        if (!gotLocal)
            return -1.0;

        auto character = gov::character(player);
        if (!memory::valid(character))
            return -1.0;

        auto root = instance::findFirstChild(character, "HumanoidRootPart");
        if (!memory::valid(root))
            return -1.0;

        auto prim = memory::read<uintptr_t>(root + Offsets::BasePart::Primitive);
        visual::Vec3 pos{};
        if (!memory::valid(prim) || !memory::read(prim + Offsets::Primitive::Position, &pos, sizeof(pos)) ||
            !std::isfinite(pos.x) || !std::isfinite(pos.y) || !std::isfinite(pos.z))
            return -1.0;

        double distance = std::hypot(pos.x - localPos.x, pos.y - localPos.y, pos.z - localPos.z);
        return std::isfinite(distance) ? distance : -1.0;
    };

    std::vector<double> distances;

    for (auto player : gov::players()) {
        auto name = instance::name(player);
        auto displayName = memory::readString(player + Offsets::Player::DisplayName);
        auto id = memory::read<int64_t>(player + Offsets::Player::UserId);

        if (!name.empty() && id > 0) {
            distances.push_back(distanceTo(player, player == local.player));
            players.push_back({std::move(name), std::move(displayName), id});
        }
    }

    loadHeadshots(client, players, epoch);

    json::Value list = json::Value::array();
    std::lock_guard hold(client->playersLock);

    for (size_t i = 0; i < players.size(); ++i) {
        const auto& player = players[i];
        auto found = client->headshots.find(player.id);
        std::string image = found == client->headshots.end() ? std::string{} : json::utf8(found->second);

        json::Value row = json::Value::object();
        row["username"] = json::Value(json::utf8(player.name));
        row["displayName"] = json::Value(json::utf8(player.displayName));
        row["userId"] = json::Value(player.id);
        row["headshot"] = json::Value(std::move(image));

        double distance = i < distances.size() ? distances[i] : -1.0;
        if (distance >= 0)
            row["distance"] = json::Value(std::round(distance * 10.0) / 10.0);

        list.push(std::move(row));
    }

    return {200, list.dump()};
}

std::pair<int, std::string> playerRequest(const std::string& method, const std::string& path, const std::string&) {
    if (path == "players")
        return method == "GET" ? playerList() : std::pair{405, std::string{}};

    return universal::tptoplayer::request(method, path);
}

}
