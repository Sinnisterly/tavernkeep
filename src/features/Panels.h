#pragma once
#include <imgui.h>

// Building blocks for the panel that opens beside the menu (renames, item tools, backups).
// Render thread only. The menu calls Begin and End around a row's panel function, and the
// pieces stack top to bottom in the game's look.
namespace Panels {

void Begin(float x0, float y0, float x1, float y1, float s);
void End();

void Title(const char* text);
void Note(const char* text);  // small wrapped text
void Gap(float px = 8);

// A text box on a stone plate. Returns true when the text changed.
bool TextBox(const char* id, char* buf, int size, float s);

// A full-width button. Returns true when clicked.
bool Button(const char* label, float s, bool gold = true);

// A scrolling list. Between BeginList and EndList, Item draws one row with an optional icon
// (the game's own picture for it) and returns true when clicked.
void BeginList(const char* id, float heightPx);
bool Item(const char* id, const char* label, const char* sub, bool selected, ImTextureID icon = ImTextureID_Invalid);
void EndList();

// Arrow buttons with a value between them, for numbers in a panel. Returns -1, 0 or +1.
int Stepper(const char* id, const char* label, const char* value);

// A label with a tick box on the right. Flips *on when clicked and returns true then.
bool Check(const char* id, const char* label, bool* on);

}  // namespace Panels
