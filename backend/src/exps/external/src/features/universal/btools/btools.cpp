#include "dm.hpp"
#include "rtti.hpp"
#include <chrono>
#include <cstring>
#include <string>
#include <vector>

// Btools for Windows, ported from Windows Ardvark's features/local/Btools.cpp.
//
// The tool classes are found at runtime through MSVC RTTI (HammerTool,
// GrabTool/DragTool, CloneTool) instead of the dumped mac vtable RVAs. The
// workspace holds two shared_ptr command slots (current + sticky); we swap
// them for a fake tool object with the chosen tool vtable, marked so the
// engine accepts it as a command for this workspace. The shared_ptr control
// block uses the MSVC layout (_Uses at +8, _Weaks at +0xC); the fake tool,
// name container and control block are deliberately never freed because the
// engine keeps shared_ptr references to them.

namespace btools {

namespace {

using uptr = uintptr_t;

constexpr int64_t kToolRefCount = -1;       // refcount field written at +8
constexpr size_t kControlBlockSize = 0x20;
constexpr size_t kControlUses = 0x8;        // MSVC _Ref_count_base::_Uses
constexpr size_t kControlWeaks = 0xC;       // MSVC _Ref_count_base::_Weaks
constexpr uint32_t kUsesValue = 0x7FFFFFF0; // far from 0: releases never destroy
constexpr uint32_t kWeaksValue = 1;
constexpr size_t kNameContainerSize = 0x40;
constexpr size_t kInlineCapacity = 15;      // RobloxString::SsoCapacity
constexpr const char* kToolName = "Tool";

struct State {
    uptr workspace = 0;
    uptr tool = 0;
    uptr ctrl = 0;
    uptr name = 0;
    uptr origCurObj = 0;
    uptr origCurCtrl = 0;
    uptr origStkObj = 0;
    uptr origStkCtrl = 0;
    uint64_t epoch = 0;
    std::string selected;
};

thread_local State state;
thread_local uptr vtables[3]{}; // Hammer, Grab, Clone (0 = not found yet)
thread_local std::chrono::steady_clock::time_point nextDiscover{};

bool usable() {
    return Offsets::Btools::MouseCommandWorkspace && Offsets::Btools::ToolAllocationSize &&
        Offsets::Btools::WorkspaceCurrentCommand && Offsets::Btools::WorkspaceCurrentRefCount &&
        Offsets::Btools::WorkspaceStickyCommand && Offsets::Btools::WorkspaceStickyRefCount;
}

uptr resolveWorkspace() {
    auto workspace = services::WorkspaceService();
    return memory::valid(workspace) ? workspace : 0;
}

std::string toolName(const config::Data& settings) {
    auto tool = settings.btools.tool;
    if (tool == "Grab" || tool == "Clone" || tool == "Hammer")
        return tool;
    return "Hammer";
}

uptr allocateZeroed(size_t size) {
    auto address = memory::allocate(size);
    if (!address)
        return 0;

    std::vector<uint8_t> zero(size, 0);
    if (!memory::write(address, zero.data(), zero.size()))
        return 0;
    return address;
}

// Roblox strings use the MSVC std::string layout: inline data at +0, length
// (int32) at +0x10, capacity at +0x18. "Tool" fits inline.
uptr makeNameContainer() {
    auto container = allocateZeroed(kNameContainerSize);
    if (!container)
        return 0;

    const size_t nameOffset = Offsets::Instance::Name;
    const size_t lengthOffset = Offsets::RobloxString::Size;
    const size_t length = std::strlen(kToolName);
    if (length > kInlineCapacity || nameOffset + lengthOffset + 16 > kNameContainerSize)
        return 0;

    std::vector<uint8_t> bytes(kNameContainerSize, 0);
    std::memcpy(bytes.data() + nameOffset, kToolName, length);
    const int32_t len = static_cast<int32_t>(length);
    const size_t capacity = kInlineCapacity;
    std::memcpy(bytes.data() + nameOffset + lengthOffset, &len, sizeof(len));
    std::memcpy(bytes.data() + nameOffset + lengthOffset + 8, &capacity, sizeof(capacity));
    if (!memory::write(container, bytes.data(), bytes.size()))
        return 0;

    return container;
}

// MSVC shared_ptr control block: _Uses (+8) huge, _Weaks (+0xC) = 1. The
// vtable slot stays null; no virtual call is made while _Uses is far from 0.
uptr makeControlBlock() {
    auto block = allocateZeroed(kControlBlockSize);
    if (!block)
        return 0;

    uint32_t uses = kUsesValue;
    uint32_t weaks = kWeaksValue;
    if (!memory::write(block + kControlUses, &uses, sizeof(uses)) ||
        !memory::write(block + kControlWeaks, &weaks, sizeof(weaks)))
        return 0;
    return block;
}

void restoreSlot(uptr workspace, uptr objectOffset, uptr ctrlOffset, uptr object, uptr ctrl,
                 uptr savedObject, uptr savedCtrl) {
    auto currentObject = memory::read<uptr>(workspace + objectOffset);
    auto currentCtrl = memory::read<uptr>(workspace + ctrlOffset);
    // Only put the original pair back if this slot still holds our fake pair.
    if (currentObject != object || currentCtrl != ctrl)
        return;
    memory::write<uptr>(workspace + objectOffset, savedObject);
    memory::write<uptr>(workspace + ctrlOffset, savedCtrl);
}

void deactivate() {
    if (state.tool && memory::valid(state.workspace)) {
        auto workspace = state.workspace;
        restoreSlot(workspace,
                    Offsets::Btools::WorkspaceCurrentCommand,
                    Offsets::Btools::WorkspaceCurrentRefCount,
                    state.tool, state.ctrl, state.origCurObj, state.origCurCtrl);
        restoreSlot(workspace,
                    Offsets::Btools::WorkspaceStickyCommand,
                    Offsets::Btools::WorkspaceStickyRefCount,
                    state.tool, state.ctrl, state.origStkObj, state.origStkCtrl);
    }
    // Deliberately do not free the fake tool, name container or control block:
    // the game still holds shared_ptr references to them.
    state = {};
}

// The tool classes may not be mapped yet while the client is still loading;
// retry at most every 2 s until all three are found. rtti::vtable caches hits.
void discover() {
    if (vtables[0] && vtables[1] && vtables[2])
        return;

    const auto now = std::chrono::steady_clock::now();
    if (nextDiscover.time_since_epoch().count() && now < nextDiscover)
        return;
    nextDiscover = now + std::chrono::seconds(2);

    if (!vtables[0])
        vtables[0] = rtti::vtableAny(Offsets::BtoolsRtti::Hammer);
    if (!vtables[1])
        vtables[1] = rtti::vtableAny(Offsets::BtoolsRtti::Grab);
    if (!vtables[2])
        vtables[2] = rtti::vtableAny(Offsets::BtoolsRtti::Clone);
}

bool activate(uptr workspace, uptr vtable) {
    if (!memory::valid(workspace) || !memory::valid(vtable))
        return false;

    const uptr toolSize = Offsets::Btools::ToolAllocationSize;
    const uptr workspaceOffset = Offsets::Btools::MouseCommandWorkspace;
    if (toolSize < 0x60 || toolSize > 0x1000 || workspaceOffset + sizeof(uptr) > toolSize ||
        Offsets::Instance::NameContainer + sizeof(uptr) > toolSize)
        return false;

    auto originalCurObj = memory::read<uptr>(workspace + Offsets::Btools::WorkspaceCurrentCommand);
    auto originalCurCtrl = memory::read<uptr>(workspace + Offsets::Btools::WorkspaceCurrentRefCount);
    auto originalStkObj = memory::read<uptr>(workspace + Offsets::Btools::WorkspaceStickyCommand);
    auto originalStkCtrl = memory::read<uptr>(workspace + Offsets::Btools::WorkspaceStickyRefCount);

    auto tool = allocateZeroed(toolSize);
    if (!tool)
        return false;

    int64_t ref = kToolRefCount;
    if (!memory::write<uptr>(tool, vtable) ||
        !memory::write(tool + 0x8, &ref, sizeof(ref)) ||
        !memory::write<uptr>(tool + workspaceOffset, workspace))
        return false;

    auto name = makeNameContainer();
    if (!name)
        return false;
    if (!memory::write<uptr>(tool + Offsets::Instance::NameContainer, name))
        return false;

    auto ctrl = makeControlBlock();
    if (!ctrl)
        return false;

    // shared_ptr pair per slot: [object @ Command, ctrl @ RefCount]
    if (!memory::write<uptr>(workspace + Offsets::Btools::WorkspaceCurrentCommand, tool) ||
        !memory::write<uptr>(workspace + Offsets::Btools::WorkspaceCurrentRefCount, ctrl) ||
        !memory::write<uptr>(workspace + Offsets::Btools::WorkspaceStickyCommand, tool) ||
        !memory::write<uptr>(workspace + Offsets::Btools::WorkspaceStickyRefCount, ctrl)) {
        memory::write<uptr>(workspace + Offsets::Btools::WorkspaceCurrentCommand, originalCurObj);
        memory::write<uptr>(workspace + Offsets::Btools::WorkspaceCurrentRefCount, originalCurCtrl);
        memory::write<uptr>(workspace + Offsets::Btools::WorkspaceStickyCommand, originalStkObj);
        memory::write<uptr>(workspace + Offsets::Btools::WorkspaceStickyRefCount, originalStkCtrl);
        return false;
    }

    state.workspace = workspace;
    state.tool = tool;
    state.ctrl = ctrl;
    state.name = name;
    state.origCurObj = originalCurObj;
    state.origCurCtrl = originalCurCtrl;
    state.origStkObj = originalStkObj;
    state.origStkCtrl = originalStkCtrl;
    state.epoch = api::current() ? api::current()->epoch.load() : 0;
    return true;
}

} // namespace

void run() {
    const auto& settings = config::current();

    if (!usable() || !settings.btools.enabled) {
        if (state.tool)
            deactivate();
        return;
    }

    const auto epoch = api::current() ? api::current()->epoch.load() : 0;
    if (state.tool && state.epoch != epoch) {
        // New process: the old workspace is gone, nothing to restore.
        state = {};
    }

    discover();
    const auto wanted = toolName(settings);
    const int index = wanted == "Grab" ? 1 : wanted == "Clone" ? 2 : 0;
    const uptr vtable = vtables[index];
    if (!vtable) {
        if (state.tool)
            deactivate();
        return;
    }

    const auto workspace = resolveWorkspace();
    // A transient miss (the 1 s service cache lookup can fail once) must not
    // drop the saved originals while our fake pair is still installed.
    if (!memory::valid(workspace))
        return;
    if (state.tool && state.workspace != workspace)
        state = {}; // new Workspace: the old pointers are gone

    if (state.tool && state.selected == wanted)
        return;

    if (state.tool)
        deactivate();
    if (activate(workspace, vtable))
        state.selected = wanted;
}

} // namespace btools
