#include "dm.hpp"
#include "fisch.hpp"
#include "reflection.hpp"
#include <chrono>
#include <cmath>
#include <cstring>
#include <string>

// Windows GUI property reads for the Fisch macro.
//
// The mac build scanned arm64 property getters at runtime (propscan.cpp).
// The current Windows dump has the GUI fields directly (offsets-win.hpp):
//   GuiBase2D::AbsolutePosition 0xf4   float[2]
//   GuiBase2D::AbsoluteSize     0xfc   float[2]
//   GuiObject::Position         0x2a8  UDim2 (4 x 32-bit)
//   GuiObject::Size             0x2c8  UDim2 (4 x 32-bit)
//   GuiObject::Visible          0x345  byte
//   GuiObject::GuiState         0x310  int32 (carried over - verified on read)
//   TextLabel::Text             0xab8  std::string
//   TextButton::Text            0xd38  std::string
//   ValueBase::Value            0xa0   bool / int32 / double / std::string
//   Sound::PlaybackSpeed        0xfc   float
// ScreenGui.Enabled has no stored offset; it is read through the runtime
// property getter. Fields with no getter path (TextBox.Text, ImageLabel.Image)
// return false so callers keep their "unknown" defaults.
namespace fisch::prop {

namespace {

bool finitePair(float a, float b, float limit) {
    return std::isfinite(a) && std::isfinite(b) && std::fabs(a) <= limit && std::fabs(b) <= limit;
}

bool plausibleText(const std::string& text) {
    if (text.size() > 4096)
        return false;
    for (unsigned char c : text) {
        if (c == '\n' || c == '\r' || c == '\t')
            continue;
        if (c < 0x20 || c == 0x7f)
            return false;
    }
    return true;
}

// MSVC std::string layout (same as memory::readString): size at +0x10,
// capacity at +0x18; heap pointer at +0 when capacity > 15, inline otherwise.
bool readStdString(uintptr_t addr, std::string& out, size_t limit = 4096) {
    if (!addr || !memory::valid(addr))
        return false;

    uint8_t raw[32]{};
    if (!memory::read(addr, raw, sizeof(raw)))
        return false;

    uint64_t len = 0;
    uint64_t cap = 0;
    std::memcpy(&len, raw + Offsets::RobloxString::Size, sizeof(len));
    std::memcpy(&cap, raw + 0x18, sizeof(cap));
    if (len > limit || cap > 0x1000000 || cap < len)
        return false;

    std::string text;
    if (cap <= Offsets::RobloxString::SsoCapacity) {
        text.assign(reinterpret_cast<const char*>(raw), static_cast<size_t>(len));
    } else {
        uintptr_t data = 0;
        std::memcpy(&data, raw, sizeof(data));
        if (!memory::valid(data))
            return false;
        text.resize(static_cast<size_t>(len));
        if (len && !memory::read(data, text.data(), static_cast<size_t>(len)))
            return false;
    }

    if (!plausibleText(text))
        return false;
    out = std::move(text);
    return true;
}

// Reads a string property at addr. Accepts an inline std::string, or (as a
// fallback) a pointer to one.
bool readTextAt(uintptr_t addr, std::string& out) {
    if (!addr || !memory::valid(addr))
        return false;
    if (readStdString(addr, out))
        return true;

    const uintptr_t ptr = memory::read<uintptr_t>(addr);
    if (ptr && ptr != addr && memory::valid(ptr) && readStdString(ptr, out))
        return true;
    return false;
}

// UDim2 is four 32-bit cells. Roblox stores UDim { float scale; int offset; },
// so X.Scale is cell 0 and Y.Scale is cell 2. If cell 2 does not look like a
// float and cell 1 does, the packed { xScale, yScale, xOff, yOff } order is
// used instead (same heuristic as the mac build).
bool readUDim2Scale(uintptr_t address, float& x, float& y) {
    uint32_t raw[4]{};
    if (!memory::read(address, raw, sizeof(raw)))
        return false;

    float f[4]{};
    std::memcpy(f, raw, sizeof(f));

    auto scaleLike = [](float value) {
        if (!std::isfinite(value))
            return false;
        float mag = std::fabs(value);
        if (mag > 1024.0f)
            return false;
        return mag == 0.0f || mag >= 1e-5f;
    };

    if (!scaleLike(f[2]) && scaleLike(f[1]) && scaleLike(f[0])) {
        x = f[0];
        y = f[1];
        return true;
    }
    if (scaleLike(f[0]) && scaleLike(f[2])) {
        x = f[0];
        y = f[2];
        return true;
    }
    if (!std::isfinite(f[0]) || std::fabs(f[0]) > 1e5f)
        return false;
    if (std::isfinite(f[2]) && std::fabs(f[2]) <= 1e5f) {
        x = f[0];
        y = f[2];
        return true;
    }
    if (std::isfinite(f[1]) && std::fabs(f[1]) <= 1e5f) {
        x = f[0];
        y = f[1];
        return true;
    }
    return false;
}

bool readByteBool(uintptr_t addr, bool& out) {
    uint8_t v = 0;
    if (!memory::read(addr, &v, sizeof(v)) || v > 1)
        return false;
    out = v != 0;
    return true;
}

} // namespace

bool pos(uintptr_t inst, visual::Vec2& out) {
    if (!inst || !memory::valid(inst) || !Offsets::GuiBase2D::AbsolutePosition)
        return false;
    float v[2]{};
    if (!memory::read(inst + Offsets::GuiBase2D::AbsolutePosition, v, sizeof(v)) || !finitePair(v[0], v[1], 1e6f))
        return false;
    out.x = v[0];
    out.y = v[1];
    return true;
}

bool size(uintptr_t inst, visual::Vec2& out) {
    if (!inst || !memory::valid(inst) || !Offsets::GuiBase2D::AbsoluteSize)
        return false;
    float v[2]{};
    if (!memory::read(inst + Offsets::GuiBase2D::AbsoluteSize, v, sizeof(v)) || !finitePair(v[0], v[1], 1e6f))
        return false;
    out.x = v[0];
    out.y = v[1];
    return true;
}

bool visible(uintptr_t inst, bool& out) {
    out = true;
    if (!inst || !memory::valid(inst) || !Offsets::GuiObject::Visible)
        return false;
    bool value = true;
    if (!readByteBool(inst + Offsets::GuiObject::Visible, value))
        return false;
    out = value;
    return true;
}

// ScreenGui.Enabled has no offset in the current Windows table. Resolve its
// getter through runtime reflection and call it on the game thread (the
// getter returns the bool in AL). A small per-thread cache keeps the call
// gate out of the 20-50 ms feature loops; it is dropped when the attachment
// epoch changes (Roblox restart or rejoin), which also drops the old getter.
bool enabled(uintptr_t inst, bool& out) {
    out = true;
    if (!inst || !memory::valid(inst))
        return false;
    if (instance::className(inst) != "ScreenGui")
        return false;

    struct Entry {
        uintptr_t inst = 0;
        uintptr_t getter = 0;
        uintptr_t accessor = 0;
        long long at = 0;
        bool value = true;
    };
    thread_local Entry entries[4];
    thread_local uint64_t epoch = 0;

    auto* client = api::current();
    uint64_t currentEpoch = client ? client->epoch.load() : 0;
    if (epoch != currentEpoch) {
        epoch = currentEpoch;
        for (auto& e : entries)
            e = Entry{};
    }

    long long now = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
    Entry* slot = nullptr;
    Entry* free = nullptr;
    for (auto& e : entries) {
        if (e.inst == inst && e.getter) {
            slot = &e;
            break;
        }
        if (!e.inst && !free)
            free = &e;
    }
    if (slot && now >= slot->at && now - slot->at < 100) {
        out = slot->value;
        return true;
    }

    uintptr_t getterFn = slot ? slot->getter : 0;
    uintptr_t accessorObj = slot ? slot->accessor : 0;
    if (!getterFn || !accessorObj) {
        for (const auto& e : entries) {
            if (e.getter && e.accessor) {
                getterFn = e.getter;
                accessorObj = e.accessor;
                break;
            }
        }
    }
    if (!getterFn || !accessorObj) {
        uintptr_t desc = reflection::property(inst, "Enabled");
        if (!desc)
            return false;
        accessorObj = reflection::accessor(desc);
        getterFn = reflection::getter(desc);
        if (!getterFn || !accessorObj)
            return false;
    }

    uintptr_t rax = 0;
    if (!tasks::call(getterFn, accessorObj, inst, 0, 0, &rax))
        return false;

    if (!slot) {
        if (!free) {
            free = &entries[0];
            for (auto& e : entries)
                if (e.at < free->at)
                    free = &e;
        }
        slot = free;
    }
    slot->inst = inst;
    slot->getter = getterFn;
    slot->accessor = accessorObj;
    slot->at = now;
    slot->value = (rax & 0xff) != 0;
    out = slot->value;
    return true;
}

bool text(uintptr_t inst, std::string& out) {
    if (!inst || !memory::valid(inst))
        return false;

    const std::string cls = instance::className(inst);
    uintptr_t offset = 0;
    if (cls == "TextLabel")
        offset = Offsets::TextLabel::Text;
    else if (cls == "TextButton")
        offset = Offsets::TextButton::Text;
    else
        return false; // TextBox.Text has no Windows offset yet

    if (!offset)
        return false;

    std::string value;
    if (!readTextAt(inst + offset, value))
        return false;
    out = std::move(value);
    return true;
}

bool stringValue(uintptr_t inst, std::string& out) {
    if (!inst || !memory::valid(inst) || !Offsets::Value::Value)
        return false;
    if (instance::className(inst) != "StringValue")
        return false;
    return readTextAt(inst + Offsets::Value::Value, out);
}

bool number(uintptr_t inst, double& out) {
    if (!inst || !memory::valid(inst) || !Offsets::Value::Value)
        return false;

    const uintptr_t addr = inst + Offsets::Value::Value;
    const std::string cls = instance::className(inst);
    if (cls == "IntValue") {
        // Windows IntValue stores the value as an int32 at the ValueBase field.
        int32_t v = 0;
        if (!memory::read(addr, &v, sizeof(v)))
            return false;
        out = static_cast<double>(v);
        return true;
    }
    if (cls == "NumberValue") {
        double v = 0;
        if (memory::read(addr, &v, sizeof(v)) && std::isfinite(v)) {
            out = v;
            return true;
        }
        float f = 0;
        if (memory::read(addr, &f, sizeof(f)) && std::isfinite(f)) {
            out = static_cast<double>(f);
            return true;
        }
        return false;
    }
    return false;
}

bool boolean(uintptr_t inst, bool& out) {
    if (!inst || !memory::valid(inst) || !Offsets::Value::Value)
        return false;
    if (instance::className(inst) != "BoolValue")
        return false;
    return readByteBool(inst + Offsets::Value::Value, out);
}

bool scale(uintptr_t inst, float& x, float& y) {
    if (!inst || !memory::valid(inst) || !Offsets::GuiObject::Size)
        return false;
    return readUDim2Scale(inst + Offsets::GuiObject::Size, x, y);
}

bool positionScale(uintptr_t inst, float& x, float& y) {
    if (!inst || !memory::valid(inst) || !Offsets::GuiObject::Position)
        return false;
    return readUDim2Scale(inst + Offsets::GuiObject::Position, x, y);
}

bool soundSpeed(uintptr_t inst, float& out) {
    if (!inst || !memory::valid(inst) || !Offsets::Sound::PlaybackSpeed)
        return false;
    float v = 0;
    if (!memory::read(inst + Offsets::Sound::PlaybackSpeed, &v, sizeof(v)) || !std::isfinite(v))
        return false;
    out = v;
    return true;
}

bool guiState(uintptr_t inst, int& out) {
    if (!inst || !memory::valid(inst) || !Offsets::GuiObject::GuiState)
        return false;
    int32_t v = 0;
    if (!memory::read(inst + Offsets::GuiObject::GuiState, &v, sizeof(v)))
        return false;
    // Enum.GuiState: Idle, Hover, Press, NonInteractable; anything else means
    // the carried-over offset does not hold a GuiState.
    if (v < 0 || v > 16)
        return false;
    out = v;
    return true;
}

void clear() {
    // Fixed offsets need no cache. The ScreenGui.Enabled getter cache is per
    // thread and clears itself when the attachment epoch changes.
}

} // namespace fisch::prop
