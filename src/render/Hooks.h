#pragma once
#include <windows.h>

// Everything that hooks into the game for drawing and input.
namespace Hooks {

// Sets up MinHook. Safe to call more than once and from any thread.
bool Init();

// Hooks Present and Reset on D3D9, the game window's message handler, XInput and SetCursorPos.
bool InstallRender(HWND gameWindow);

// Called from our dinput8 proxy with each DirectInput object the game makes,
// so the game's mouse and keyboard reads can be emptied while the menu is open.
void WatchDirectInput(void* directInput);

// While on, presses of the free camera's keys (I J K L U O and Shift) don't reach the game, so
// I doesn't open the inventory while you fly. Releases still go through. Any thread.
void BlockCameraKeys(bool on);

}  // namespace Hooks
