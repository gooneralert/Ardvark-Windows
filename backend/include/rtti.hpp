#pragma once

#include <cstdint>

// Runtime MSVC RTTI vtable lookup in the attached Roblox client.
// Given a mangled RTTI name such as ".?AVFastClusterEntity@Graphics@RBX@@",
// resolves name -> TypeDescriptor -> CompleteObjectLocator -> primary
// vtable. Returns 0 when the class is not present. Successful lookups are
// cached per image base; misses are not cached so a class that loads later
// can still be found.
namespace rtti {

uintptr_t vtable(const char* mangledName);
uintptr_t vtableAny(const char* const* names); // null-terminated list

}
