#pragma once
#include <imgui.h>

#include <initializer_list>

struct IDirect3DDevice9;

// The locked look (design/locked/mockup-v1.html) drawn with ImGui.
// Sizes passed in are mockup pixels; every helper multiplies by the scale s.
namespace Skin {

namespace Col {
constexpr ImU32 Ink = IM_COL32(16, 10, 5, 255);
constexpr ImU32 Cream = IM_COL32(255, 243, 184, 255);
constexpr ImU32 White = IM_COL32(255, 255, 255, 255);
constexpr ImU32 Cyan = IM_COL32(134, 242, 255, 255);
constexpr ImU32 Green = IM_COL32(134, 255, 92, 255);
constexpr ImU32 Red = IM_COL32(255, 122, 114, 255);
constexpr ImU32 Salmon = IM_COL32(255, 140, 110, 255);
constexpr ImU32 Gold = IM_COL32(255, 211, 90, 255);
constexpr ImU32 Grey = IM_COL32(163, 156, 140, 255);
constexpr ImU32 WhyText = IM_COL32(58, 42, 16, 255);
}  // namespace Col

struct Image {
  ImTextureID id = ImTextureID_Invalid;
  float w = 0, h = 0;
  explicit operator bool() const { return id != ImTextureID_Invalid; }
};

struct Stop {
  float at;
  ImU32 col;
};

// A solid ring outside a box, like CSS "box-shadow: 0 0 0 Npx colour".
struct Ring {
  float spread;
  ImU32 col;
};

enum class Badge { Host, ServerCall, HostHelps, Local };

// Loads fonts into ImGui and bakes every texture. Call after ImGui_ImplDX9_Init.
bool Create(IDirect3DDevice9* device);
void Destroy();

ImFont* BodyFont();
ImFont* TitleFont();
const Image& Art(const char* name);  // "corner", "clamp", "crest", "i-heart", "tile-red", "credit", ...

// Basic shapes
void Gradient(ImDrawList* dl, ImVec2 a, ImVec2 b, float rounding, std::initializer_list<Stop> stops, bool vertical = true);
void Rings(ImDrawList* dl, ImVec2 a, ImVec2 b, float rounding, std::initializer_list<Ring> rings, float s);
void SoftShadow(ImDrawList* dl, ImVec2 a, ImVec2 b, float rounding, float offsetY, float blur, ImU32 col, float s);
void Glow(ImDrawList* dl, ImVec2 a, ImVec2 b, float rounding, float spread, ImU32 col, float s);

// Text with the game's thick dark outline. size is in mockup pixels.
ImVec2 TextSize(ImFont* font, float size, const char* text, float s);
float BodyPx(float cssSize, float s);  // ImGui font size for a mockup px size in the body font
void Text(ImDrawList* dl, ImFont* font, float size, ImVec2 pos, ImU32 col, const char* text, float s, float outline = 1.5f);

// Pieces of the menu
void Panel(ImDrawList* dl, ImVec2 a, ImVec2 b, float s, bool compact = false);
void Plank(ImDrawList* dl, ImVec2 a, ImVec2 b, float s);
void TitlePlate(ImDrawList* dl, ImVec2 a, ImVec2 b, float s);
void BrandTitle(ImDrawList* dl, ImVec2 leftMid, float s, const char* text);  // a ^ before a letter draws it large: "^Tavern^keep"
float BrandTitleWidth(float s, const char* text);
void PortraitRing(ImDrawList* dl, ImVec2 center, float s);
void Tile(ImDrawList* dl, ImVec2 a, float size, const char* colour, const char* icon, bool on, bool greyed, float s);
void OButton(ImDrawList* dl, ImVec2 center, float size, bool on, float s);
void Plate(ImDrawList* dl, ImVec2 a, ImVec2 b, float s);
float DrawBadge(ImDrawList* dl, ImVec2 rightMid, Badge kind, float s, const char* text = nullptr);  // returns its width
void ButtonFace(ImDrawList* dl, ImVec2 a, ImVec2 b, bool gold, bool hovered, float s);
void Label(ImDrawList* dl, ImVec2 pos, const char* text, float s);     // the tan section tag
float LabelWidth(const char* text, float s);
void DetailsBox(ImDrawList* dl, ImVec2 a, ImVec2 b, float s);
void Credit(ImDrawList* dl, ImVec2 topCenter, float s);
void Arrow(ImDrawList* dl, ImVec2 center, bool left, float s);

}  // namespace Skin
