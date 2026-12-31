#include "dm.hpp"

namespace chams {

// Ghost: fill 0, flags 0, colour param, opaque white ColorData (Ardvark
// EngineChams "ghost").
void ghost(uintptr_t layer, uint32_t param) {
    memory::write<uint8_t>(layer + Offsets::MaterialLayer::FillModeByte, 0);
    memory::write<uint32_t>(layer + Offsets::MaterialLayer::MatFlags, 0);
    memory::write<uint32_t>(layer + Offsets::MaterialLayer::Param, param);
    memory::write<uint32_t>(layer + Offsets::MaterialLayer::Flags2, 0);
    memory::write<uint32_t>(layer + Offsets::MaterialLayer::ColorData, 0xFFFFFFFFu);
}

}
