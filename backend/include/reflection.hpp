#pragma once

#include "roblox.hpp"
#include <string>
#include <vector>

// Windows runtime reflection: ClassDescriptor -> PropertyDescriptor /
// FunctionDescriptor lookups. Used by the call gate, instance::property and
// the Fisch GUI property reads. All functions return 0 when the descriptor
// layout cannot be read; callers must cope with 0.
namespace reflection {

struct Member {
    uintptr_t desc = 0;
    std::string type;
};

// ClassDescriptor of an instance (read from the instance header).
uintptr_t classDescriptor(uintptr_t inst);

// PropertyDescriptor with this name on the instance's class (0 if missing).
uintptr_t property(uintptr_t inst, const std::string& name);
// GetSetImpl accessor object of a PropertyDescriptor (0 if absent).
uintptr_t accessor(uintptr_t propertyDesc);
// Accessor vtable entries. Getter is called as getter(accessor, ...) on the
// game thread (see tasks::hit); setter as setter(accessor, instance, value).
uintptr_t getter(uintptr_t propertyDesc);
uintptr_t setter(uintptr_t propertyDesc);
// Field offset hint for a property (0 on Windows: the accessor entry adjusts
// the instance itself, there is no sub-object offset to derive).
uintptr_t propertyOffset(uintptr_t propertyDesc);

// FunctionDescriptor with this name on the instance's class (0 if missing).
uintptr_t function(uintptr_t inst, const std::string& name);
// Address of the function pointer slot inside a FunctionDescriptor.
uintptr_t functionSlot(uintptr_t functionDesc);

// Every .data slot that currently holds the implementation of a bound method
// called `name` (used by the call gate to pick a hot slot).
std::vector<uintptr_t> boundSlots(const char* name);

// ClassDescriptor* for a class name through the Creators map (0 if missing).
// The ICreator object lives at ClassDescriptor + ClassDescriptor::Creator.
uintptr_t creator(const std::string& className);

}
