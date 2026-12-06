#include "render/Overlay.h"

#include <d3d9.h>
#include <Xinput.h>

#include <atomic>
#include <mutex>
#include <vector>

#include <imgui.h>
#include <backends/imgui_impl_dx9.h>
#include <backends/imgui_impl_win32.h>

#include "core/Config.h"
#include "core/Log.h"
#include "features/Feature.h"
#include "features/Scene.h"
#include "render/Icons.h"
#include "render/Menu.h"
#include "render/Skin.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace Overlay {
namespace {

std::atomic<bool> g_open{false};
std::atomic<bool> g_justOpened{false};
bool g_ready = false;
bool g_failed = false;
HWND g_window = nullptr;
XInputGetStateFn g_realXInput = nullptr;
WORD g_lastPadButtons = 0;
int g_lastKey = 0;
bool g_lastKeyDown = false;

// Window messages arrive on the game thread but ImGui runs on the render thread,
// so they wait here and get handed to ImGui at the start of the next frame.
struct Msg {
  UINT msg;
  WPARAM wp;
  LPARAM lp;
};
std::mutex g_queueMutex;
std::vector<Msg> g_queue;

void SetOpen(bool open) {
  if (g_open.exchange(open) == open) return;
  if (open) g_justOpened = true;
  Log::Info(open ? "Menu opened" : "Menu closed");
}

bool Init(IDirect3DDevice9* device, HWND window) {
  IMGUI_CHECKVERSION();
  ImGui::CreateContext();
  ImGuiIO& io = ImGui::GetIO();
  io.IniFilename = nullptr;  // our settings live in Tavernkeep.ini
  io.LogFilename = nullptr;
  io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
  ImGui::StyleColorsDark();
  if (!ImGui_ImplWin32_Init(window) || !ImGui_ImplDX9_Init(device)) {
    Log::Error("ImGui could not start on the game's device");
    return false;
  }
  Skin::Create(device);
  Log::Info("ImGui is up (%s)", ImGui::GetVersion());
  return true;
}

// Back + RB on the first pad opens and closes the menu.
void CheckPad() {
  if (!g_realXInput) return;
  XINPUT_STATE st{};
  if (g_realXInput(0, &st) != ERROR_SUCCESS) { g_lastPadButtons = 0; return; }
  const WORD combo = XINPUT_GAMEPAD_BACK | XINPUT_GAMEPAD_RIGHT_SHOULDER;
  WORD now = st.Gamepad.wButtons;
  if ((now & combo) == combo && (g_lastPadButtons & combo) != combo) SetOpen(!g_open);
  g_lastPadButtons = now;
}

bool GameHasFocus() {
  DWORD pid = 0;
  GetWindowThreadProcessId(GetForegroundWindow(), &pid);
  return pid == GetCurrentProcessId();
}

// The menu key is read straight from the keyboard, so it works whichever window the game
// sends its keys to. The message handler only hides the key from the game.
void CheckMenuKey() {
  int key = Config::Get().menuKey;
  bool down = GameHasFocus() && (GetAsyncKeyState(key) & 0x8000);
  if (key != g_lastKey) {
    // Just rebound: the new key is probably still held, so wait for the next press.
    g_lastKey = key;
    g_lastKeyDown = down;
    return;
  }
  if (down && !g_lastKeyDown && !Menu::WaitingForKey()) SetOpen(!g_open);
  g_lastKeyDown = down;
}

// The aim keys from the Hotkeys page, only with the menu closed so they never fire while typing.
void CheckAimKeys() {
  static bool allyWas = false, spawnWas = false;
  auto& cfg = Config::Get();
  bool ready = !g_open && GameHasFocus() && !Menu::WaitingForKey();
  bool ally = ready && cfg.allyKey && (GetAsyncKeyState(cfg.allyKey) & 0x8000);
  bool spawn = ready && cfg.spawnKey && (GetAsyncKeyState(cfg.spawnKey) & 0x8000);
  if (ally && !allyWas) {
    Log::Info("Ally key pressed");
    Feat::PressRow("Make the enemy you aim at an ally");
  }
  if (spawn && !spawnWas) {
    Log::Info("Spawn again key pressed");
    Feat::RepeatLastSpawn();
  }
  allyWas = ally, spawnWas = spawn;
}

bool IsInputMessage(UINT msg) {
  return (msg >= WM_KEYFIRST && msg <= WM_KEYLAST) || (msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST) || msg == WM_INPUT ||
         msg == WM_SETCURSOR;
}

}  // namespace

void SetRealXInput(XInputGetStateFn fn) { g_realXInput = fn; }

bool IsBlockingInput() { return g_open; }

bool OnWindowMessage(HWND, UINT msg, WPARAM wp, LPARAM lp) {
  bool keyDown = msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN;
  bool keyUp = msg == WM_KEYUP || msg == WM_SYSKEYUP;
  bool firstPress = keyDown && !(lp & (1 << 30));

  if (firstPress && Menu::WaitingForKey()) {
    Menu::KeyChosen((int)wp);
    return true;
  }
  if ((keyDown || keyUp) && (int)wp == Config::Get().menuKey) return true;  // opening and closing is done in CheckMenuKey
  // Focus changes always go to ImGui so it doesn't think a key is still held.
  if (msg == WM_KILLFOCUS || msg == WM_SETFOCUS || msg == WM_ACTIVATEAPP) {
    std::lock_guard lock(g_queueMutex);
    g_queue.push_back({msg, wp, lp});
    return false;
  }
  if (!g_open) return false;
  if (msg == WM_SYSKEYDOWN && wp == VK_F4) return false;  // Alt+F4 still closes the game
  if (IsInputMessage(msg)) {
    if (msg == WM_SETCURSOR) {
      SetCursor(nullptr);  // ImGui draws its own pointer
      return true;
    }
    std::lock_guard lock(g_queueMutex);
    g_queue.push_back({msg, wp, lp});
    return true;
  }
  if (msg == WM_CHAR) {
    std::lock_guard lock(g_queueMutex);
    g_queue.push_back({msg, wp, lp});
    return true;
  }
  return false;
}

void OnPresent(IDirect3DDevice9* device, HWND window) {
  if (g_failed) return;
  if (!g_ready) {
    D3DDEVICE_CREATION_PARAMETERS cp{};
    if (!window && SUCCEEDED(device->GetCreationParameters(&cp))) window = cp.hFocusWindow;
    g_window = window;
    g_ready = Init(device, window);
    g_failed = !g_ready;
    if (!g_ready) return;
  }
  if (window && window != g_window) {
    // The game moved to a new window. ImGui reads the mouse relative to its window, so tell it.
    ImGui_ImplWin32_Shutdown();
    ImGui_ImplWin32_Init(window);
    g_window = window;
    Log::Info("Menu follows the game to window %p", (void*)window);
  }
  CheckMenuKey();
  CheckAimKeys();
  CheckPad();

  std::vector<Msg> msgs;
  {
    std::lock_guard lock(g_queueMutex);
    msgs.swap(g_queue);
  }
  // ESP and the other world drawing show with the menu closed too.
  bool open = g_open;
  if (!open && !Scene::HasAnything()) return;

  ImGuiIO& io = ImGui::GetIO();
  if (open) {
    if (g_justOpened.exchange(false)) io.ClearInputKeys();
    for (auto& m : msgs) ImGui_ImplWin32_WndProcHandler(g_window, m.msg, m.wp, m.lp);
  }

  ImGui_ImplDX9_NewFrame();
  ImGui_ImplWin32_NewFrame();
  ImGui::NewFrame();
  io.MouseDrawCursor = open;
  Scene::Draw(ImGui::GetBackgroundDrawList(), io.DisplaySize.x, io.DisplaySize.y);
  if (open && Menu::Draw(io.DisplaySize.x, io.DisplaySize.y) == Menu::Result::Close) SetOpen(false);
  ImGui::EndFrame();
  ImGui::Render();

  // The game may leave sRGB writes or a colour mask on. Draw plainly, then put its settings back.
  DWORD srgb = 0, mask = 0, mip = 0, srgbTex = 0;
  device->GetRenderState(D3DRS_SRGBWRITEENABLE, &srgb);
  device->GetRenderState(D3DRS_COLORWRITEENABLE, &mask);
  device->GetSamplerState(0, D3DSAMP_MIPFILTER, &mip);
  device->GetSamplerState(0, D3DSAMP_SRGBTEXTURE, &srgbTex);
  device->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
  device->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
  device->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_LINEAR);
  device->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, FALSE);
  ImGui_ImplDX9_RenderDrawData(ImGui::GetDrawData());
  device->SetRenderState(D3DRS_SRGBWRITEENABLE, srgb);
  device->SetRenderState(D3DRS_COLORWRITEENABLE, mask);
  device->SetSamplerState(0, D3DSAMP_MIPFILTER, mip);
  device->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, srgbTex);
}

void OnBeforeReset() {
  Icons::Clear();  // we hold references to game textures, and a reset fails while any are held
  if (g_ready) ImGui_ImplDX9_InvalidateDeviceObjects();
}

void OnAfterReset() {
  if (g_ready) ImGui_ImplDX9_CreateDeviceObjects();
}

}  // namespace Overlay
