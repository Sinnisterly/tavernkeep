#pragma once
#include <vector>

#include "ue3/Core.h"

// Finding actors in the loaded map. Game thread only.
namespace UE3::World {

// Live actors of this class or any subclass. The list is rebuilt at most once a second from the
// levels' own actor lists, and dead actors are dropped each time you ask, so it is safe to use right away.
std::vector<Obj> All(const char* className);

// True while the actor is still in the object list and not being destroyed.
bool Alive(Obj actor);

// True if o's class is cls or a subclass of it.
bool IsA(Obj o, Obj cls);

}  // namespace UE3::World
