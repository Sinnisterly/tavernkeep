#pragma once
#include <string>
#include <vector>

#include <imgui.h>

// Things drawn over the game world: ESP, enemy labels, range rings and short info lines.
// The game thread rebuilds the list each tick with the camera it used, and the render thread
// projects and draws the latest list every frame, menu open or not.
namespace Scene {

struct Vec {
  float x = 0, y = 0, z = 0;
};

// Where the camera is, as the game stores it (rotation in Unreal units, 65536 per turn).
struct View {
  Vec loc;
  int pitch = 0, yaw = 0, roll = 0;
  float fov = 90;
};

enum class Kind { Enemy, Loot, Player, Tower, Ring, Text };

struct Mark {
  Kind kind = Kind::Enemy;
  Vec pos;              // feet for actors, centre for rings and text
  float height = 0;     // actor height, for boxes
  float radius = 0;     // actor width for boxes, or a ring's radius
  float health = -1;    // 0 to 1, or -1 for none
  std::string label;    // name line
  std::string sub;      // second line (health numbers, level)
  ImU32 col = IM_COL32(255, 255, 255, 255);
  bool boss = false;
  bool inSight = true;
};

// Game thread.
void Begin(const View& v);
void Add(Mark m);
void Info(std::string line);  // a line in the info box at the top left
void Commit();

// Render thread. Style comes from the ESP rows.
void Draw(ImDrawList* dl, float W, float H);
bool HasAnything();

// Unreal units to metres (the game uses about 50 per metre for heroes).
inline float Metres(float units) { return units / 50.0f; }

}  // namespace Scene
