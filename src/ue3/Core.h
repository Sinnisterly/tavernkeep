#pragma once
#include <cstdint>
#include <string>

// Raw access to UE3 objects in this 32-bit build.
// The UObject layout comes from Core\Classes\Object.uc in the dev kit:
//   0x00 vtable, 0x04 index, 0x08 flags (8 bytes), 0x28 Outer, 0x2C Name, 0x34 Class, 0x38 Archetype.
namespace UE3 {

using Obj = uintptr_t;  // address of a UObject, 0 for none

namespace Off {
inline constexpr uintptr_t Index = 0x04;
inline constexpr uintptr_t Outer = 0x28;
inline constexpr uintptr_t Name = 0x2C;
inline constexpr uintptr_t Class = 0x34;
}  // namespace Off

// Finds the global object and name lists. Returns false until the engine has filled them.
bool FindGlobals();
uintptr_t ObjectsAddr();
uintptr_t NamesAddr();

int ObjectCount();
Obj ObjectAt(int i);
int NameCount();
std::string NameText(int index);

std::string NameOf(Obj o);   // "Actor"
Obj ClassOf(Obj o);
Obj OuterOf(Obj o);
std::string PathOf(Obj o);   // "Engine.Actor"

// Index of this text in the name list, or -1. Remembered after the first look.
int FindName(const char* text);

// First object with this name whose class is named className, e.g. Find("Actor", "Class").
// The answer is remembered, so calling it every tick is cheap. A miss is looked for again
// after a couple of seconds, in case the game loads the object later.
Obj Find(const char* name, const char* className, const char* outerName = nullptr);

}  // namespace UE3
