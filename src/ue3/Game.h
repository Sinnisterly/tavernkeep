#pragma once
#include <string>

// What the menu shows about the current game. Safe to call from any thread: it only reads memory.
namespace UE3::Game {

enum class Role { Unknown, Solo, Host, Guest };

// Call after Layout::Discover. Until then everything reads as Unknown.
void SetReady();

// Looks the world up again at most every couple of seconds, so calling it every frame is fine.
Role CurrentRole();
std::string MapName();

}  // namespace UE3::Game
