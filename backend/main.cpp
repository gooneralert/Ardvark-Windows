#include "dm.hpp"
#include <filesystem>
#include <string>

// Default config lives next to the executable; config::load() still prefers
// the user copy in Documents/Ardvark/External/Configs when it exists.
static std::string defaultConfigPath() {
    wchar_t buffer[MAX_PATH]{};
    DWORD length = GetModuleFileNameW(nullptr, buffer, MAX_PATH);
    if (length == 0 || length >= MAX_PATH)
        return "config.jsonc";

    return (std::filesystem::path(buffer).parent_path() / "config.jsonc").string();
}

int main() {
    api::Core api(config::load(defaultConfigPath()));
    return api.run();
}
