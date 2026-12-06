#pragma once
#include <imgui.h>

#include "ue3/Core.h"

// The game's own pictures (item icons and the like) for drawing in our panels.
namespace Icons {

// Game thread: the texture behind an icon. Accepts a texture, or a material that uses one
// (item icons are materials). 0 if none is found.
UE3::Obj TextureOf(UE3::Obj surface);

// Render thread: something ImGui can draw for a game texture, or ImTextureID_Invalid if the
// texture isn't loaded on the card right now. Looked up again every few seconds, since the
// game swaps texture memory as it streams.
ImTextureID Get(UE3::Obj texture);

// Render thread: drops every held texture (before a device reset).
void Clear();

}  // namespace Icons
