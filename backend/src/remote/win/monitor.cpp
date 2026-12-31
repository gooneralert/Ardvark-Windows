#include "dm.hpp"
#include "remote.hpp"

// Windows: remote event capture is not available. Capture::start() refuses
// and the HTTP API reports the monitor as stopped (see PORTING.md).

namespace remote::target {

Stub stub() {
    return {};
}

structs::ResolvedTypes types(uintptr_t) {
    return {};
}

}

namespace remote::monitor {

Session::Session(Config value) : cfg(std::move(value)) {}
Session::~Session() = default;

int Session::run(const std::function<bool()>&) {
    return 1;
}

bool Session::install() {
    return false;
}

void Session::remove() {}

size_t Session::drain(format::Writer&) {
    return 0;
}

bool Session::slice(uint64_t, size_t, std::vector<uint8_t>&) {
    return false;
}

Capture::~Capture() {
    stop();
}

bool Capture::start(Config) {
    return false;
}

void Capture::stop() {
    stopFlag = true;
    if (thread.joinable())
        thread.join();
    active = false;
}

bool Capture::running() const {
    return active;
}

std::vector<format::Event> Capture::take() {
    std::lock_guard hold(lock);
    std::vector<format::Event> out(events.begin(), events.end());
    events.clear();
    return out;
}

}
