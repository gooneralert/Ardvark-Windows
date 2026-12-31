#include "dm.hpp"
#include "json.hpp"
#include <charconv>
#include <cstdio>

namespace api {

static constexpr size_t pageSize = 200;

static std::string address(uintptr_t inst) {
    char buffer[32]{};
    std::snprintf(buffer, sizeof(buffer), "0x%llx", static_cast<unsigned long long>(inst));
    return buffer;
}

static size_t childCount(uintptr_t inst) {
    return instance::children(inst).size();
}

static json::Value item(uintptr_t inst, uintptr_t parent, const std::string& path) {
    json::Value row = json::Value::object();
    row["name"] = json::Value(json::utf8(instance::name(inst)));
    row["class"] = json::Value(json::utf8(instance::className(inst)));
    row["path"] = json::Value(json::utf8(path));
    row["address"] = json::Value(address(inst));
    row["parent"] = json::Value(address(parent));
    row["count"] = json::Value(childCount(inst));
    return row;
}

std::pair<int, std::string> instanceRequest(const std::string& method, const std::string& path) {
    if (method != "GET")
        return {405, {}};
    if (!ready())
        return {503, {}};

    auto* client = current();
    auto epoch = client->epoch.load();
    auto game = client->game.load();
    auto inst = game;
    auto route = std::string("/instances");
    size_t offset = 0;

    if (path != "instances") {
        auto pos = sizeof("instances/") - 1;
        while (pos < path.size()) {
            auto end = path.find('/', pos);
            auto last = end == std::string::npos ? path.size() : end;
            auto first = path.data() + pos;
            auto finish = path.data() + last;
            size_t index = 0;

            if (first != finish && *first == '@') {
                ++first;
                auto result = std::from_chars(first, finish, index);
                if (first == finish || result.ec != std::errc{} || result.ptr != finish || end != std::string::npos)
                    return {404, {}};
                offset = index;
                break;
            }

            auto result = std::from_chars(first, finish, index);
            if (first == finish || result.ec != std::errc{} || result.ptr != finish)
                return {404, {}};

            auto child = instance::children(inst, index, 1);
            if (child.empty())
                return {404, {}};

            inst = child.front();
            route += "/" + std::to_string(index);
            pos = last + 1;
            if (end != std::string::npos && pos == path.size())
                return {404, {}};
        }
    }

    if (!memory::valid(inst))
        return {404, {}};

    bool more = false;
    auto children = instance::children(inst, offset, pageSize, &more);
    json::Value list = json::Value::array();
    const auto& base = route;

    for (size_t i = 0; i < children.size(); ++i) {
        auto child = base + "/" + std::to_string(offset + i);
        list.push(item(children[i], inst, child));
    }

    if (client->epoch.load() != epoch || client->game.load() != game)
        return {503, {}};

    json::Value object = json::Value::object();
    object["name"] = json::Value(json::utf8(instance::name(inst)));
    object["class"] = json::Value(json::utf8(instance::className(inst)));
    object["path"] = json::Value(json::utf8(base));
    object["offset"] = json::Value(offset);
    object["children"] = std::move(list);
    object["address"] = json::Value(address(inst));
    object["parent"] = json::Value(address(instance::parent(inst)));
    object["count"] = json::Value(childCount(inst));
    if (more)
        object["next"] = json::Value(json::utf8(base + "/@" + std::to_string(offset + children.size())));

    return {200, object.dump()};
}

}
