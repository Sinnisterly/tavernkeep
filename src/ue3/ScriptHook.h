#pragma once
#include <cstdint>

#include "ue3/Core.h"

// Hooks on UnrealScript functions that the game only ever calls from other script, such as the
// shop calling RemoveBankedMana. Those never pass through ProcessEvent, but every script function
// body runs through UObject::ProcessInternal, so that is what gets hooked.
namespace UE3::ScriptHook {

// Runs on the game thread just before the function body. locals holds the parameters, laid out as
// in docs/sdk/classes.txt. caller is the script function that made the call, or 0 if it came from
// native code. Return true to skip the body (then fill in the result yourself if it has one).
using Callback = bool (*)(Obj self, Obj func, uint8_t* locals, void* result, Obj caller);

// Finds ProcessInternal and hooks it. Call after Layout::Discover.
bool Install();

// Calls cb whenever className.funcName runs, on any object of that class.
// Subclasses that override the function have their own copy, so watch those by their own class name.
bool Watch(const char* className, const char* funcName, Callback cb);

// Same, for every class under baseClass that has its own copy of the function (overrides).
// Returns how many copies were found.
int WatchAll(const char* baseClass, const char* funcName, Callback cb);

bool WatchFunction(Obj func, Callback cb);

// Inside a callback: where an out parameter really lives. When script calls script, the body reads
// and writes the caller's variable, not the copy in locals, so a change has to go here.
// offset is the parameter's place in locals. Falls back to locals + offset.
uint8_t* OutParam(int offset);

}  // namespace UE3::ScriptHook
