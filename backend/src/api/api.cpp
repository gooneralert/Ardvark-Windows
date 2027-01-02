#include <winsock2.h>
#include "dm.hpp"
#include "fisch.hpp"
#include "remote.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <limits>
#include <mutex>
#include <tlhelp32.h>

// Win32 port of the mac api.mm: process scan (Toolhelp32), clients, the
// HTTP server route and the main loop (replaces the NSRunLoop timer).

namespace api {

static std::atomic_flag closing = ATOMIC_FLAG_INIT;

bool stopping() {
    return closing.test(std::memory_order_relaxed);
}

static BOOL WINAPI consoleHandler(DWORD type) {
    switch (type) {
    case CTRL_C_EVENT:
    case CTRL_BREAK_EVENT:
    case CTRL_CLOSE_EVENT:
    case CTRL_SHUTDOWN_EVENT:
    case CTRL_LOGOFF_EVENT:
        closing.test_and_set(std::memory_order_relaxed);
        return TRUE;
    default:
        return FALSE;
    }
}

// First HTTP port; extra attached clients use base + n. ARDVARK_PORT lets
// test instances run next to a live app without binding the same port.
static uint16_t basePort() {
    wchar_t value[16]{};
    const DWORD length = GetEnvironmentVariableW(L"ARDVARK_PORT", value, 16);
    if (length > 0 && length < 16) {
        const int port = _wtoi(value);
        if (port >= 1024 && port <= 65535 - 64)
            return static_cast<uint16_t>(port);
    }
    return 6760;
}

// True when a loopback port can be bound. Windows SO_REUSEADDR lets a second
// socket bind over a live listener, so check with an exclusive bind first.
static bool portFree(uint16_t port) {
    static std::once_flag once;
    static bool winsock = false;
    std::call_once(once, [] {
        WSADATA data{};
        winsock = WSAStartup(MAKEWORD(2, 2), &data) == 0;
    });
    if (!winsock)
        return false;

    SOCKET fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (fd == INVALID_SOCKET)
        return false;

    BOOL exclusive = TRUE;
    setsockopt(fd, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&exclusive), sizeof(exclusive));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

    bool free = bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0;
    closesocket(fd);
    return free;
}

static bool creationTime(pid_t targetPid, uint64_t& sec, uint64_t& usec) {
    HANDLE handle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(targetPid));
    if (!handle)
        return false;

    FILETIME created{}, exited{}, kernel{}, user{};
    bool ok = GetProcessTimes(handle, &created, &exited, &kernel, &user) != 0;
    CloseHandle(handle);
    if (!ok)
        return false;

    // 100 ns ticks since 1601, split so Process keeps its sec/usec ordering.
    uint64_t ticks = (static_cast<uint64_t>(created.dwHighDateTime) << 32) | created.dwLowDateTime;
    sec = ticks / 10000000ULL;
    usec = (ticks % 10000000ULL) / 10ULL;
    return true;
}

std::vector<Process> robloxProcesses() {
    std::vector<Process> out;

    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
        return out;

    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (Process32FirstW(snapshot, &entry)) {
        do {
            if (_wcsicmp(entry.szExeFile, L"RobloxPlayerBeta.exe") != 0)
                continue;

            Process proc{};
            proc.pid = static_cast<pid_t>(entry.th32ProcessID);
            if (proc.pid <= 0 || !creationTime(proc.pid, proc.sec, proc.usec))
                continue;

            memory::Target target{};
            if (memory::inspect(proc.pid, target)) {
                proc.arch = target.arch;
                proc.image = target.base;

                // FakeDataModel chain + loaded Workspace check (a DataModel
                // with a place id wins over the Roblox app's menu DataModel);
                // falls back to a .data slot scan when the voted slot is stale.
                proc.ready = gov::game(target.handle, target.base) != 0;
                memory::release(target);
            }

            out.push_back(proc);
        } while (Process32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);

    return out;
}

// "version-<hash>" folder name of a Roblox client executable, for example
// C:\Users\x\AppData\Local\Roblox\Versions\version-dad5a61e875c45b3\RobloxPlayerBeta.exe
static std::string versionFromImage(pid_t targetPid) {
    HANDLE handle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(targetPid));
    if (!handle)
        return {};

    wchar_t path[1024]{};
    DWORD size = static_cast<DWORD>(std::size(path));
    const bool ok = QueryFullProcessImageNameW(handle, 0, path, &size) != 0;
    CloseHandle(handle);
    if (!ok)
        return {};

    const std::wstring full(path, size);
    std::wstring name;
    for (size_t at = full.find(L"\\Versions\\"); at != std::wstring::npos; at = full.find(L"\\Versions\\", at + 1)) {
        const size_t start = at + 10;
        const size_t end = full.find(L'\\', start);
        if (end != std::wstring::npos) {
            name = full.substr(start, end - start);
            break;
        }
    }

    std::string out;
    for (wchar_t ch : name) {
        if ((ch >= L'0' && ch <= L'9') || (ch >= L'a' && ch <= L'z') || (ch >= L'A' && ch <= L'Z') || ch == L'-' || ch == L'_' || ch == L'.')
            out.push_back(static_cast<char>(ch));
    }
    return out;
}

// Roblox version of the running client in this Windows session (newest first)
// and whether any RobloxPlayerBeta.exe is running at all.
static std::pair<std::string, bool> runningVersion() {
    DWORD session = 0;
    const bool haveSession = ProcessIdToSessionId(GetCurrentProcessId(), &session) != 0;

    bool seen = false;
    bool bestSameSession = false;
    uint64_t bestSec = 0;
    uint64_t bestUsec = 0;
    std::string best;

    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
        return {best, seen};

    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (Process32FirstW(snapshot, &entry)) {
        do {
            if (_wcsicmp(entry.szExeFile, L"RobloxPlayerBeta.exe") != 0)
                continue;
            seen = true;
            const pid_t pid = static_cast<pid_t>(entry.th32ProcessID);
            std::string version = versionFromImage(pid);
            if (version.empty())
                continue;
            DWORD other = 0;
            const bool sameSession = haveSession && ProcessIdToSessionId(static_cast<DWORD>(pid), &other) && other == session;
            uint64_t sec = 0;
            uint64_t usec = 0;
            creationTime(pid, sec, usec);
            const bool better = best.empty() ||
                (sameSession != bestSameSession ? sameSession : (sec != bestSec ? sec > bestSec : usec > bestUsec));
            if (better) {
                bestSameSession = sameSession;
                bestSec = sec;
                bestUsec = usec;
                best = std::move(version);
            }
        } while (Process32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return {best, seen};
}

std::pair<int, std::string> robloxVersionRequest(const std::string& method, pid_t pid) {
    if (method != "GET")
        return {405, {}};

    const std::string expected = Offsets::ClientVersion;
    std::string actual = pid > 0 ? versionFromImage(pid) : std::string{};
    bool running = !actual.empty();
    if (actual.empty()) {
        auto found = runningVersion();
        actual = std::move(found.first);
        running = found.second;
    }

    // none: no Roblox process; unknown: Roblox runs but its version folder could
    // not be read; match / mismatch: compared with the offsets.
    const char* state = !running ? "none" : actual.empty() ? "unknown" : (_stricmp(actual.c_str(), expected.c_str()) == 0 ? "match" : "mismatch");
    const bool ok = !strcmp(state, "match") || !strcmp(state, "none");

    std::string body = "{\"expected\":\"" + expected + "\",\"actual\":";
    body += actual.empty() ? "null" : "\"" + actual + "\"";
    body += std::string(",\"ok\":") + (ok ? "true" : "false");
    body += std::string(",\"state\":\"") + state + "\"";
    body += ",\"pid\":" + std::to_string(pid) + "}";
    return {200, body};
}

Attachment::~Attachment() {
    memory::release(target);
}

Client::Client(const config::Data& defaults) : settings(std::make_shared<config::State>(defaults)), server(settings) {
    remote = std::make_shared<remote::monitor::Capture>();
    server.route = [this](const std::string& method, const std::string& path, const std::string& body) -> std::pair<int, std::string> {
        auto attached = std::atomic_load(&handle);

        if (path == "aimdebug") {
            if (method != "GET")
                return {405, {}};
            return {200, input::traceJson()};
        }

        if (path == "position/save" || path == "position/teleport") {
            if (!attached)
                return {503, {}};

            bind(this);
            if (method != "POST")
                return {405, {}};

            bool ok = path == "position/save" ? position::save() : position::teleport();
            return ok ? std::pair{200, std::string("{\"ok\":true}")} : std::pair{409, std::string("{\"error\":\"position unavailable\"}")};
        }

        if (path == "players" || path.rfind("players/", 0) == 0) {
            if (!attached)
                return {503, {}};

            bind(this);
            return playerRequest(method, path, body);
        }

        if (path == "instances" || path.rfind("instances/", 0) == 0) {
            if (!attached)
                return {503, {}};

            bind(this);
            return instanceRequest(method, path);
        }

        if (path == "game") {
            if (!attached)
                return {503, {}};

            bind(this);
            return gameRequest(method, path);
        }

        if (path == "place") {
            // Answers even without a Roblox process, with placeId 0.
            bind(this);
            return placeRequest(method, path);
        }

        if (path == "robloxversion") {
            // Answers without an attached game; compares the Roblox client
            // version with the offsets this build was made for.
            pid_t pid = 0;
            {
                std::lock_guard hold(lock);
                pid = proc.pid;
            }
            return robloxVersionRequest(method, pid);
        }

        if (path == "remote") {
            if (!attached)
                return {503, {}};

            bind(this);
            return remoteRequest(method, path);
        }

        if (path.rfind("fisch/", 0) == 0) {
            if (!attached)
                return {503, {}};

            bind(this);
            return fisch::request(method, path, body);
        }

        if (path == "pfmods/state") {
            if (method != "GET")
                return {405, {}};
            if (!attached)
                return {503, {}};

            bind(this);
            return {200, pfmods::state()};
        }

        if (path == "pftracers/state") {
            if (method != "GET")
                return {405, {}};
            if (!attached)
                return {503, {}};

            bind(this);
            return {200, games::phantomforces::tracers::state()};
        }

        return {405, {}};
    };
}

bool Client::attach(const Process& value) {
    auto target = std::make_shared<Attachment>();

    if (!memory::inspect(value.pid, target->target))
        return false;

    uint64_t sec = 0;
    uint64_t usec = 0;
    if (!creationTime(value.pid, sec, usec) || sec != value.sec || usec != value.usec)
        return false;

    clear();
    proc = value;
    std::atomic_store(&handle, std::move(target));

    return true;
}

void Client::detach() {
    {
        std::lock_guard<std::mutex> hold(lock);
        std::atomic_store(&handle, std::shared_ptr<Attachment>{});
        proc = {};
    }

    clear();
}

void Client::clear() {
    remote->stop();
    tasks::clear(calls);
    flying = false;
    moved = false;
    rescuing = false;
    silentTarget = 0;
    click = false;
    {
        std::lock_guard hold(positionLock);
        savedPosition = {};
        hasSavedPosition = false;
    }
    input = false;
    inputId = UINT64_MAX;
    game = 0;
    ++epoch;

    std::scoped_lock hold(player.lock, npcs.lock, wall, playersLock, pfTracerLock);

    walls.reset();
    frames = {};
    pfTracers.clear();
    fischFrames.clear();
    poses.clear();
    headshots.clear();

    for (auto& key : keys)
        key = false;

    player.data = {};
    player.next = {};

    npcs.saved.clear();
}

static thread_local Client* bound = nullptr;
static thread_local std::shared_ptr<Attachment> active;
static thread_local memory::Target empty;
static thread_local config::Data options{};

void bind(Client* client) {
    bound = client;
    tasks::use(client ? &client->calls : nullptr);
    refresh();
}

bool refresh() {
    if (!bound) {
        memory::use(nullptr);
        active.reset();
        return false;
    }

    // refresh() runs in every hot loop (5 ms main loop, 16 ms feature thread,
    // overlay), so copy the config only when it changed.
    thread_local uint64_t optionsOwner = 0;
    thread_local uint64_t optionsRevision = 0;
    const config::State* source = bound->settings.get();
    const uint64_t owner = source->instanceId();
    const uint64_t revision = source->revision();
    if (optionsOwner != owner || optionsRevision != revision) {
        options = source->current();
        optionsOwner = owner;
        optionsRevision = revision;
    }

    auto target = std::atomic_load(&bound->handle);
    memory::use(target ? &target->target : &empty);
    active = std::move(target);

    auto game = bound->game.load();

    return active && game && gov::game(memory::base()) == game;
}

bool ready() {
    return !bound || refresh();
}

Client* current() {
    return bound;
}

Store& store() {
    return bound->saved;
}

Core::Core(const config::Data& value) : defaults(value) {}

bool Core::update(std::vector<Process> list) {
    std::sort(list.begin(), list.end(), [](const Process& left, const Process& right) {
        if (left.sec != right.sec)
            return left.sec < right.sec;

        if (left.usec != right.usec)
            return left.usec < right.usec;

        return left.pid < right.pid;
    });

    list.erase(std::unique(list.begin(), list.end()), list.end());

    for (auto& client : clients) {
        if (client->proc.pid && std::find(list.begin(), list.end(), client->proc) == list.end())
            client->detach();
    }

    for (const auto& proc : list) {
        auto found = std::find_if(clients.begin(), clients.end(), [&](const auto& client) {
            return client->proc == proc;
        });

        if (found != clients.end()) {
            (*found)->proc = proc;
            continue;
        }

        if (!proc.ready)
            continue;

        auto free = std::find_if(clients.begin(), clients.end(), [](const auto& client) {
            return client->proc.pid == 0;
        });

        if (free != clients.end()) {
            if (!(*free)->attach(proc))
                return false;

            continue;
        }

        const uint16_t base = basePort();
        if (clients.size() > std::numeric_limits<uint16_t>::max() - base)
            return false;

        auto client = std::make_unique<Client>(defaults);

        if (!client->attach(proc))
            return false;

        // The frontend scans 6760-6775. Skip a port held by an older backend
        // process so the new client can still connect.
        bool listening = false;
        for (uint16_t offset = 0; offset < 16; ++offset) {
            uint16_t port = static_cast<uint16_t>(base + offset);
            if (!portFree(port))
                continue;

            listening = client->server.start(port);
            break;
        }

        if (!listening)
            return false;

        clients.push_back(std::move(client));
    }

    // Keep a live game on the lowest client port. When Roblox restarts, the
    // new process can attach to a second client (port 6761) while the old one
    // is still closing. When the old client is free again, move the
    // attachment down to it: the frontend stays on the first port.
    for (size_t i = 0; i < clients.size(); ++i) {
        if (clients[i]->proc.pid)
            continue;
        for (size_t j = i + 1; j < clients.size(); ++j) {
            if (!clients[j]->proc.pid)
                continue;
            if (clients[i]->attach(clients[j]->proc))
                clients[j]->detach();
            break;
        }
    }

    return true;
}

int Core::run() {
    SetConsoleCtrlHandler(consoleHandler, TRUE);

    size_t started = 0;
    auto next = std::chrono::steady_clock::time_point{};

    while (true) {
        if (stopping()) {
            for (auto& client : clients) {
                if (client->fly.joinable())
                    client->fly.join();
                if (client->freecam.joinable())
                    client->freecam.join();
                if (client->aim.joinable())
                    client->aim.join();
                client->server.stop();
            }
            return 0;
        }

        auto now = std::chrono::steady_clock::now();

        if (now >= next) {
            auto list = robloxProcesses();
            update(list);

            for (auto& client : clients) {
                bind(client.get());
                auto game = active ? gov::game(memory::base()) : 0;

                if (client->game != game) {
                    client->clear();
                    client->game = game;
                }
            }

            next = now + std::chrono::seconds(1);
        }

        while (started < clients.size()) {
            auto client = clients[started++].get();
            bind(client);
            features::start();

            std::thread([client] {
                bind(client);
                uint64_t epoch = 0;

                while (true) {
                    if (!ready()) {
                        client->saved.values.clear();
                    } else {
                        if (epoch != client->epoch) {
                            client->saved.values.clear();
                            epoch = client->epoch;
                        }

                        features::update();
                    }

                    std::this_thread::sleep_for(std::chrono::milliseconds(16));
                }
            }).detach();

            overlay::run(true);
        }

        // Windows VK codes run up to 0xFE (the mac key codes only went to
        // 132), so every key code is polled instead of just the first 160.
        std::array<pid_t, 256> pressed{};

        for (int code = 0; code < 256; ++code)
            pressed[code] = input::take(code);

        for (const auto& client : clients) {
            tasks::poll(client->calls);
            bind(client.get());

            if (ready()) {
                input::update();
                clicktp::run();
            } else {
                client->input = false;
                client->inputId = UINT64_MAX;
                client->click = false;
            }

            if (!input::focused()) {
                for (auto& down : client->keys)
                    down = false;
                continue;
            }

            const auto& settings = config::current();
            auto pid = memory::processId();
            bool jump = features::on(features::Name::Infjump);

            if (!jump)
                client->keys[VK_SPACE] = false;

            for (int code = 0; code < static_cast<int>(client->keys.size()); ++code) {
                if (code == VK_SPACE && !jump)
                    continue;

                if (pressed[code] == pid)
                    client->keys[code] = true;
            }

            for (const auto& [name, codes] : settings.toggles()) {
                for (int code : codes) {
                    if (code < 0 || code >= static_cast<int>(pressed.size()))
                        continue;

                    if (pressed[code] == pid) {
                        bool held = true;
                        for (int other : codes) {
                            if (other != code && (other < 0 || other >= static_cast<int>(pressed.size()) || !input::held(other))) {
                                held = false;
                                break;
                            }
                        }
                        if (held)
                            client->settings->toggle(name);
                        break;
                    }
                }
            }
        }

        // 10 ms keeps key toggles instant and halves the idle main-loop load.
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}

}

namespace config {

const Data& current() {
    return api::current() ? api::options : settings;
}

}
