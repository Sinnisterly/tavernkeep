#pragma once
#include <cstdint>

#include "ue3/Core.h"

// Offsets inside UStruct, UProperty and UFunction for this build.
// We don't hard-code them: each one is found at startup by checking it against values we already know.
namespace UE3::Layout {

struct Offsets {
  uintptr_t fieldNext = 0;     // UField: next field in the chain (0x3C, or 0x40 when UField also holds SuperField)
  uintptr_t superField = 0;    // UStruct: parent class or struct
  uintptr_t children = 0;      // UStruct: first field (property, function, const, ...)
  uintptr_t propertySize = 0;  // UStruct: size of an instance
  uintptr_t arrayDim = 0;      // UProperty: static array length, 1 for most
  uintptr_t elementSize = 0;   // UProperty: bytes per element
  uintptr_t offset = 0;        // UProperty: where the value sits in the object
  uintptr_t functionFlags = 0; // UFunction: FUNC_* bits
  uintptr_t propertyFlags = 0; // UProperty: CPF_* bits (8 bytes), tells params, out params and the return value apart
  uintptr_t boolMask = 0;      // UBoolProperty: which bit of the shared 4 bytes this bool uses
  int processEventSlot = -1;   // vtable index of UObject::ProcessEvent
};

// Returns false and logs which offset couldn't be found.
bool Discover();
const Offsets& Get();

// Offset of a property by name, searching the class and its parents. -1 if not found.
int PropertyOffset(Obj cls, const char* name);

// The property object itself (for bool masks and sizes), searching parents too. 0 if not found.
Obj FindProperty(Obj cls, const char* name);

}  // namespace UE3::Layout
