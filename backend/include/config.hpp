#pragma once

#include "settings.hpp"
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <mutex>
#include <utility>
#include <vector>

namespace config {

struct Data : Values {
    std::shared_ptr<const void> root;

    void read();
    bool boolean(const char* group, const char* key) const;
    int integer(const char* group, const char* key) const;
    float number(const char* group, const char* key) const;
    std::string text(const char* group, const char* key) const;
    std::vector<std::string> strings(const char* group, const char* key) const;
    Range range(const char* group, const char* field) const;
    std::vector<int> binding(const char* group, const char* field) const;
    std::vector<std::pair<std::string, std::vector<int>>> toggles() const;
};

extern Data settings;
const Data& current();

Data load(const std::string& path);
Data parse(const std::string& text);

}

namespace config {

bool readSettings(const config::Data& settings, const std::string& feature, std::string& json);
bool readSettings(const config::Data& settings, std::string& json);
bool updateSettings(config::Data& settings, const std::string& feature, const std::string& json);

class State {
public:
    explicit State(const config::Data& defaults);

    config::Data current() const;
    config::Data defaults() const;
    bool update(const std::string& feature, const std::string& json);
    bool load(const std::string& json);
    bool toggle(const std::string& feature);

    // Goes up on every change, so hot loops can skip copying the whole config.
    uint64_t revision() const { return version.load(std::memory_order_relaxed); }
    // Unique per State object, so a cache never matches a different instance.
    uint64_t instanceId() const { return id; }

private:
    static std::atomic<uint64_t> nextId;
    mutable std::mutex lock;
    config::Data initial;
    config::Data values;
    const uint64_t id;
    std::atomic<uint64_t> version{0};
};

}
