#pragma once

// The menu window and the first-run warning. Runs inside an ImGui frame on the render thread.
namespace Menu {

enum class Result { StayOpen, Close };

// Draws whichever is due: the first-run warning, or the menu. Returns Close when the player closes it.
Result Draw(float screenW, float screenH);

// While true, the next key pressed is taken for the hotkey being set (handled by Overlay).
bool WaitingForKey();
void KeyChosen(int vk);

// The tab the menu shows right now, or nullptr when it's closed, searching or on Hotkeys. Any thread.
const char* ShownTab();

}  // namespace Menu
