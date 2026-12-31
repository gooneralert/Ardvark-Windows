////////////////////////////////////////////////////////
////////////////////////////
//////////////
// PLEASE USE 'config.jsonc' TO EDIT THE CONFIG OPTIONS             <---------------------------------
//////////////
////////////////////////////
////////////////////////////////////////////////////////
// -yeenrux

#include "dm.hpp"
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <shlobj.h>

namespace config {

Data settings;

// Same location the frontend uses:
// <Documents>/Ardvark/External/Configs/config.jsonc (Tauri document_dir()).
static std::filesystem::path savedConfig() {
    std::filesystem::path base;
    PWSTR documents = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &documents)) && documents) {
        base = documents;
        CoTaskMemFree(documents);
    }
    if (base.empty()) {
        if (const char* profile = std::getenv("USERPROFILE"))
            base = std::filesystem::path(profile) / "Documents";
    }
    if (base.empty())
        return {};
    return base / "Ardvark" / "External" / "Configs" / "config.jsonc";
}

Data load(const std::string& path) {
    std::filesystem::path source(std::u8string(path.begin(), path.end()));
    auto saved = savedConfig();
    if (!saved.empty() && std::filesystem::exists(saved))
        source = std::move(saved);

    std::ifstream file(source, std::ios::binary);
    std::string text{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    settings = parse(text);
    return settings;
}

}
