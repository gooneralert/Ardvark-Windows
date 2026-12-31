#include "dm.hpp"
#include "json.hpp"
#include "remote.hpp"

// Windows port of the mac remote.mm. There is no x64 remote capture in this
// build: Capture::start() returns false, so POST answers 409 with the
// stopped status while GET/DELETE keep the mac response shapes.

namespace api {

static std::string status(Client* client) {
    json::Value events = json::Value::array();
    for (const auto& event : client->remote->take()) {
        json::Value item = json::Value::object();
        item["count"] = json::Value(static_cast<int64_t>(event.count));
        item["from"] = json::Value(json::utf8(event.from));
        item["type"] = json::Value(json::utf8(event.type));
        item["lua"] = json::Value(json::utf8(event.lua));
        events.push(std::move(item));
    }

    json::Value info = json::Value::object();
    info["running"] = json::Value(client->remote->running());
    info["events"] = std::move(events);
    return info.dump();
}

std::pair<int, std::string> remoteRequest(const std::string& method, const std::string&) {
    auto* client = current();
    if (!client || !client->remote)
        return {503, {}};

    if (method == "GET") {
        auto body = status(client);
        return body.empty() ? std::pair{500, std::string{}} : std::pair{200, std::move(body)};
    }

    if (method == "DELETE") {
        client->remote->stop();
        return {200, "{\"running\":false}"};
    }

    if (method != "POST")
        return {405, {}};
    if (!ready())
        return {409, {}};
    // Only x64 (the arch this port targets) reaches the start attempt;
    // Capture::start() always returns false on Windows.
    if (client->proc.arch != CPU_TYPE_X86_64)
        return {409, {}};
    if (client->remote->running())
        return {409, status(client)};

    remote::monitor::Config cfg{};
    cfg.pid = client->proc.pid;
    cfg.fire = true;
    cfg.eventIn = true;
    cfg.unreliableFire = true;
    cfg.unreliableIn = true;
    cfg.invoke = true;
    cfg.functionIn = true;

    if (!client->remote->start(std::move(cfg)))
        return {409, status(client)};

    return {202, status(client)};
}

}
