#pragma once
#include <windows.h>

struct IDirect3DDevice9;

// The ImGui side: sets ImGui up on the game's device, draws the menu once a frame
// and decides whether game input is blocked.
namespace Overlay {

// Called once per frame from Present, on the render thread.
void OnPresent(IDirect3DDevice9* device, HWND window);
void OnBeforeReset();
void OnAfterReset();

// Called from the game's message handler, on the game thread. Returns true to hide the message from the game.
bool OnWindowMessage(HWND window, UINT msg, WPARAM wp, LPARAM lp);

// True while the menu (or the first-run warning) is on screen and game input should be blocked.
bool IsBlockingInput();

// Read the pad through the real XInput, so our own combo check isn't blocked by our own hook.
using XInputGetStateFn = DWORD(WINAPI*)(DWORD, void*);
void SetRealXInput(XInputGetStateFn fn);

}  // namespace Overlay
