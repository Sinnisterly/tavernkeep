#pragma once
#include <functional>

#include "ue3/Core.h"

// Gets our code onto the game thread. ProcessEvent is hooked, and each time the local
// player's PlayerTick goes through it, the queued work runs there, once per frame.
namespace UE3::GameThread {

// Hooks ProcessEvent. Call after Layout::Discover.
bool Install();

// Runs task on the game thread at the start of the next player tick. Safe from any thread.
void Post(std::function<void()> task);

// Runs fn on the game thread every player tick, after the posted work. Set once at startup.
void OnTick(void (*fn)());

// True once a local player has ticked, so posted work will run.
bool Running();

// The local player's controller, as of the last tick. Use it on the game thread.
Obj LocalController();

}  // namespace UE3::GameThread
