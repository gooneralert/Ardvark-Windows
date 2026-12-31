#include "dm.hpp"

// Windows print.
//
// The mac build ran LogService::Print through a hand-built mach thread. The
// Windows dump has no LogService::Print offset (see PORTING.md) and the
// Windows task queue calls are not available, so printing reports
// "unavailable" (rbxPrint returns 1). The declarations in include/roblox.hpp
// are kept so callers compile unchanged.
int rbxPrint(PrintType type, const std::string& text) {
    (void)type;
    (void)text;
    return 1;
}
