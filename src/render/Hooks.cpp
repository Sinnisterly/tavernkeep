#include "render/Hooks.h"

#include <d3d9.h>
#define DIRECTINPUT_VERSION 0x0800
#include <dinput.h>
#include <Xinput.h>
#include <MinHook.h>

#include <atomic>
#include <iterator>
#include <cstring>
#include <mutex>

#include "core/Log.h"
#include "render/Overlay.h"

namespace Hooks {
namespace {

std::once_flag g_initOnce;
bool g_initOk = false;

bool Hook(void* target, void* detour, void** original, const char* what) {
  if (MH_CreateHook(target, detour, original) != MH_OK || MH_EnableHook(target) != MH_OK) {
    Log::Error("Could not hook %s", what);
    return false;
  }
  return true;
}

// ---------- D3D9 ----------
// vtable slots from d3d9.h: IDirect3DDevice9 Reset 16, Present 17; IDirect3DSwapChain9 Present 3.
using PresentFn = HRESULT(WINAPI*)(IDirect3DDevice9*, const RECT*, const RECT*, HWND, const RGNDATA*);
using ResetFn = HRESULT(WINAPI*)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);
using ChainPresentFn = HRESULT(WINAPI*)(IDirect3DSwapChain9*, const RECT*, const RECT*, HWND, const RGNDATA*, DWORD);

PresentFn g_present = nullptr;
ResetFn g_reset = nullptr;
ChainPresentFn g_chainPresent = nullptr;
std::atomic<bool> g_loggedPresent{false};

void WatchWindow(HWND wnd);

// The window the game is drawing to right now. UE3 can swap its window out after startup,
// so this is asked again every frame instead of trusting the one found at startup.
HWND PresentWindow(IDirect3DDevice9* device, HWND overrideWnd) {
  if (overrideWnd) return overrideWnd;
  HWND wnd = nullptr;
  IDirect3DSwapChain9* chain = nullptr;
  if (SUCCEEDED(device->GetSwapChain(0, &chain)) && chain) {
    D3DPRESENT_PARAMETERS pp{};
    if (SUCCEEDED(chain->GetPresentParameters(&pp))) wnd = pp.hDeviceWindow;
    chain->Release();
  }
  if (!wnd) {
    D3DDEVICE_CREATION_PARAMETERS cp{};
    if (SUCCEEDED(device->GetCreationParameters(&cp))) wnd = cp.hFocusWindow;
  }
  return wnd;
}

void DrawOverlay(IDirect3DDevice9* device, HWND overrideWnd, const char* via) {
  if (!g_loggedPresent.exchange(true)) Log::Info("Drawing through %s", via);
  HWND wnd = PresentWindow(device, overrideWnd);
  WatchWindow(wnd);
  if (SUCCEEDED(device->BeginScene())) {
    Overlay::OnPresent(device, wnd);
    device->EndScene();
  }
}

HRESULT WINAPI HookPresent(IDirect3DDevice9* device, const RECT* src, const RECT* dst, HWND wnd, const RGNDATA* dirty) {
  DrawOverlay(device, wnd, "the device's Present");
  return g_present(device, src, dst, wnd, dirty);
}

HRESULT WINAPI HookChainPresent(IDirect3DSwapChain9* chain, const RECT* src, const RECT* dst, HWND wnd, const RGNDATA* dirty, DWORD flags) {
  IDirect3DDevice9* device = nullptr;
  if (SUCCEEDED(chain->GetDevice(&device)) && device) {
    DrawOverlay(device, wnd, "the swap chain's Present");
    device->Release();
  }
  return g_chainPresent(chain, src, dst, wnd, dirty, flags);
}

HRESULT WINAPI HookReset(IDirect3DDevice9* device, D3DPRESENT_PARAMETERS* params) {
  Overlay::OnBeforeReset();
  HRESULT hr = g_reset(device, params);
  if (SUCCEEDED(hr)) Overlay::OnAfterReset();
  else Log::Warn("Device reset failed (0x%08lX)", hr);
  return hr;
}

// A throwaway device on a hidden window, only to read the vtables every D3D9 device shares.
bool HookD3D9() {
  HMODULE d3d9 = GetModuleHandleW(L"d3d9.dll");
  auto create = d3d9 ? reinterpret_cast<IDirect3D9*(WINAPI*)(UINT)>(GetProcAddress(d3d9, "Direct3DCreate9")) : nullptr;
  if (!create) { Log::Error("d3d9.dll is not loaded"); return false; }
  IDirect3D9* d3d = create(D3D_SDK_VERSION);
  if (!d3d) { Log::Error("Direct3DCreate9 failed"); return false; }

  HWND temp = CreateWindowExW(0, L"STATIC", L"", WS_OVERLAPPEDWINDOW, 0, 0, 64, 64, nullptr, nullptr, nullptr, nullptr);
  D3DPRESENT_PARAMETERS pp{};
  pp.Windowed = TRUE;
  pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
  pp.hDeviceWindow = temp;
  pp.BackBufferFormat = D3DFMT_UNKNOWN;
  IDirect3DDevice9* dev = nullptr;
  HRESULT hr = d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_NULLREF, temp, D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp, &dev);
  if (FAILED(hr)) hr = d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, temp, D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp, &dev);
  if (FAILED(hr) || !dev) {
    Log::Error("Could not make a test D3D9 device (0x%08lX)", hr);
    d3d->Release();
    DestroyWindow(temp);
    return false;
  }
  void** devVt = *reinterpret_cast<void***>(dev);
  void* present = devVt[17];
  void* reset = devVt[16];
  void* chainPresent = nullptr;
  IDirect3DSwapChain9* chain = nullptr;
  if (SUCCEEDED(dev->GetSwapChain(0, &chain)) && chain) {
    chainPresent = (*reinterpret_cast<void***>(chain))[3];
    chain->Release();
  }
  dev->Release();
  d3d->Release();
  DestroyWindow(temp);

  bool ok = Hook(present, &HookPresent, reinterpret_cast<void**>(&g_present), "D3D9 Present") &&
            Hook(reset, &HookReset, reinterpret_cast<void**>(&g_reset), "D3D9 Reset");
  // UE3 may present through a swap chain instead of the device. Hook both; whichever runs draws the menu.
  if (ok && chainPresent) Hook(chainPresent, &HookChainPresent, reinterpret_cast<void**>(&g_chainPresent), "D3D9 swap chain Present");
  return ok;
}

// ---------- Game window ----------
// Every window we have hooked, with the game's own handler for it. Only a few ever show up.
struct Hooked {
  HWND wnd;
  WNDPROC original;
};
std::mutex g_wndMutex;
Hooked g_hooked[8]{};
int g_hookedCount = 0;

WNDPROC OriginalFor(HWND wnd) {
  std::lock_guard lock(g_wndMutex);
  for (int i = 0; i < g_hookedCount; ++i)
    if (g_hooked[i].wnd == wnd) return g_hooked[i].original;
  return nullptr;
}

std::atomic<bool> g_loggedWndKeys{false};

LRESULT CALLBACK HookWndProc(HWND wnd, UINT msg, WPARAM wp, LPARAM lp) {
  WNDPROC original = OriginalFor(wnd);
  if (msg == WM_KEYDOWN && !g_loggedWndKeys.exchange(true)) Log::Info("Keys reach our window handler too");
  if (Overlay::OnWindowMessage(wnd, msg, wp, lp)) return msg == WM_SETCURSOR ? TRUE : 0;
  return original ? CallWindowProcW(original, wnd, msg, wp, lp) : DefWindowProcW(wnd, msg, wp, lp);
}

// Puts our handler on a window we haven't hooked yet. Cheap enough to call every frame.
void WatchWindow(HWND wnd) {
  if (!wnd || !IsWindow(wnd)) return;
  // Once per window. If something else wraps the handler after us, we stay underneath it.
  if (OriginalFor(wnd)) return;
  std::lock_guard lock(g_wndMutex);
  // Drop windows that are gone, so the list never fills up.
  int kept = 0;
  for (int i = 0; i < g_hookedCount; ++i)
    if (IsWindow(g_hooked[i].wnd) && g_hooked[i].wnd != wnd) g_hooked[kept++] = g_hooked[i];
  g_hookedCount = kept;
  if (g_hookedCount == (int)std::size(g_hooked)) return;
  // Record the slot first, so a message that arrives during the swap already finds the game's handler.
  int slot = g_hookedCount++;
  g_hooked[slot] = {wnd, reinterpret_cast<WNDPROC>(GetWindowLongPtrW(wnd, GWLP_WNDPROC))};
  LONG_PTR old = SetWindowLongPtrW(wnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&HookWndProc));
  if (!old) {
    --g_hookedCount;
    Log::Error("Could not hook the message handler of window %p (error %lu)", (void*)wnd, GetLastError());
    return;
  }
  g_hooked[slot].original = reinterpret_cast<WNDPROC>(old);
  wchar_t cls[128]{};
  GetClassNameW(wnd, cls, 128);
  RECT r{};
  GetClientRect(wnd, &r);
  Log::Info("Hooked window %p (%ls, %ldx%ld)", (void*)wnd, cls, r.right, r.bottom);
}

// ---------- Mouse position ----------
// The game may pull the cursor back to the middle every frame. While the menu is open it stays where you put it.
using SetCursorPosFn = BOOL(WINAPI*)(int, int);
SetCursorPosFn g_setCursorPos = nullptr;

BOOL WINAPI HookSetCursorPos(int x, int y) {
  if (Overlay::IsBlockingInput()) return TRUE;
  return g_setCursorPos(x, y);
}

// ---------- XInput (the pad) ----------
using XInputGetStateFn = DWORD(WINAPI*)(DWORD, XINPUT_STATE*);
XInputGetStateFn g_xinputGetState = nullptr;

DWORD WINAPI HookXInputGetState(DWORD user, XINPUT_STATE* state) {
  DWORD r = g_xinputGetState(user, state);
  if (r == ERROR_SUCCESS && state && Overlay::IsBlockingInput()) std::memset(&state->Gamepad, 0, sizeof state->Gamepad);
  return r;
}

void HookXInput() {
  // The game imports XInputGetState from xinput1_3.dll by number (2).
  HMODULE x = GetModuleHandleW(L"xinput1_3.dll");
  if (!x) x = LoadLibraryW(L"xinput1_3.dll");
  void* fn = x ? reinterpret_cast<void*>(GetProcAddress(x, reinterpret_cast<LPCSTR>(2))) : nullptr;
  if (!fn) { Log::Warn("xinput1_3.dll not found, the pad won't be blocked while the menu is open"); return; }
  if (Hook(fn, &HookXInputGetState, reinterpret_cast<void**>(&g_xinputGetState), "XInputGetState"))
    Overlay::SetRealXInput(reinterpret_cast<Overlay::XInputGetStateFn>(g_xinputGetState));
}

// ---------- DirectInput (device reads) ----------
// The game opens DirectInput in shared mode, so Windows still sends its window the usual messages.
// While the menu is open the reads come back empty so the game doesn't act on them.
// vtable slots from dinput.h: IDirectInput8 CreateDevice 3; IDirectInputDevice8 GetDeviceState 9, GetDeviceData 10.
using CreateDeviceFn = HRESULT(WINAPI*)(void*, REFGUID, void**, LPUNKNOWN);
using GetDeviceStateFn = HRESULT(WINAPI*)(void*, DWORD, LPVOID);
using GetDeviceDataFn = HRESULT(WINAPI*)(void*, DWORD, LPDIDEVICEOBJECTDATA, LPDWORD, DWORD);

CreateDeviceFn g_createDevice = nullptr;
GetDeviceStateFn g_getDeviceState = nullptr;
GetDeviceDataFn g_getDeviceData = nullptr;
std::mutex g_diMutex;

HRESULT WINAPI HookGetDeviceState(void* dev, DWORD size, LPVOID data) {
  HRESULT hr = g_getDeviceState(dev, size, data);
  if (SUCCEEDED(hr) && data && Overlay::IsBlockingInput()) std::memset(data, 0, size);
  return hr;
}

HRESULT WINAPI HookGetDeviceData(void* dev, DWORD objSize, LPDIDEVICEOBJECTDATA data, LPDWORD inOut, DWORD flags) {
  HRESULT hr = g_getDeviceData(dev, objSize, data, inOut, flags);
  // Read the events so they don't pile up, then tell the game there were none.
  if (SUCCEEDED(hr) && inOut && Overlay::IsBlockingInput()) *inOut = 0;
  return hr;
}

HRESULT WINAPI HookCreateDevice(void* di, REFGUID guid, void** out, LPUNKNOWN outer) {
  HRESULT hr = g_createDevice(di, guid, out, outer);
  if (SUCCEEDED(hr) && out && *out) {
    std::lock_guard lock(g_diMutex);
    if (!g_getDeviceState) {
      void** vt = *reinterpret_cast<void***>(*out);
      Hook(vt[9], &HookGetDeviceState, reinterpret_cast<void**>(&g_getDeviceState), "DirectInput GetDeviceState");
      Hook(vt[10], &HookGetDeviceData, reinterpret_cast<void**>(&g_getDeviceData), "DirectInput GetDeviceData");
    }
  }
  return hr;
}

// ---------- Message pump ----------
// Key and mouse messages are posted, so they all come out of GetMessage or PeekMessage before the
// game's window sees them. Reading them here works even if something else owns the window handler.
// A message the menu takes is turned into WM_NULL, which the game ignores.
using PeekMessageFn = BOOL(WINAPI*)(LPMSG, HWND, UINT, UINT, UINT);
using GetMessageFn = BOOL(WINAPI*)(LPMSG, HWND, UINT, UINT);
PeekMessageFn g_peekW = nullptr, g_peekA = nullptr;
GetMessageFn g_getW = nullptr, g_getA = nullptr;
std::atomic<bool> g_loggedPump{false};

std::atomic<bool> g_blockCameraKeys{false};

bool IsCameraKey(WPARAM vk) {
  switch (vk) {
    case 'I': case 'J': case 'K': case 'L': case 'U': case 'O': case VK_SHIFT: case VK_LSHIFT: case VK_RSHIFT: return true;
    default: return false;
  }
}

void FilterMessage(MSG* m) {
  if (!m || !m->hwnd) return;
  if (g_blockCameraKeys && (m->message == WM_KEYDOWN || m->message == WM_SYSKEYDOWN) && IsCameraKey(m->wParam)) {
    m->message = WM_NULL;
    return;
  }
  bool input = (m->message >= WM_KEYFIRST && m->message <= WM_KEYLAST) || (m->message >= WM_MOUSEFIRST && m->message <= WM_MOUSELAST);
  if (input && !g_loggedPump.exchange(true)) Log::Info("Keys and mouse come through the message pump");
  if (!Overlay::OnWindowMessage(m->hwnd, m->message, m->wParam, m->lParam)) return;
  // Windows only turns a key press into a typed letter when the game passes the press to
  // TranslateMessage. The game never sees the presses the menu takes, so do it here. The letter
  // comes back through the pump as WM_CHAR and goes to the menu's text boxes.
  if (m->message == WM_KEYDOWN || m->message == WM_SYSKEYDOWN) TranslateMessage(m);
  m->message = WM_NULL;
}

BOOL WINAPI HookPeekW(LPMSG m, HWND w, UINT lo, UINT hi, UINT remove) {
  BOOL r = g_peekW(m, w, lo, hi, remove);
  if (r && (remove & PM_REMOVE)) FilterMessage(m);
  return r;
}
BOOL WINAPI HookPeekA(LPMSG m, HWND w, UINT lo, UINT hi, UINT remove) {
  BOOL r = g_peekA(m, w, lo, hi, remove);
  if (r && (remove & PM_REMOVE)) FilterMessage(m);
  return r;
}
BOOL WINAPI HookGetW(LPMSG m, HWND w, UINT lo, UINT hi) {
  BOOL r = g_getW(m, w, lo, hi);
  if (r > 0) FilterMessage(m);
  return r;
}
BOOL WINAPI HookGetA(LPMSG m, HWND w, UINT lo, UINT hi) {
  BOOL r = g_getA(m, w, lo, hi);
  if (r > 0) FilterMessage(m);
  return r;
}

void HookMessagePump(HMODULE user32) {
  Hook(reinterpret_cast<void*>(GetProcAddress(user32, "PeekMessageW")), &HookPeekW, reinterpret_cast<void**>(&g_peekW), "PeekMessageW");
  Hook(reinterpret_cast<void*>(GetProcAddress(user32, "PeekMessageA")), &HookPeekA, reinterpret_cast<void**>(&g_peekA), "PeekMessageA");
  Hook(reinterpret_cast<void*>(GetProcAddress(user32, "GetMessageW")), &HookGetW, reinterpret_cast<void**>(&g_getW), "GetMessageW");
  Hook(reinterpret_cast<void*>(GetProcAddress(user32, "GetMessageA")), &HookGetA, reinterpret_cast<void**>(&g_getA), "GetMessageA");
}

}  // namespace

void BlockCameraKeys(bool on) { g_blockCameraKeys = on; }

bool Init() {
  std::call_once(g_initOnce, [] {
    MH_STATUS s = MH_Initialize();
    g_initOk = (s == MH_OK || s == MH_ERROR_ALREADY_INITIALIZED);
    if (!g_initOk) Log::Error("MinHook failed to start (%d)", (int)s);
  });
  return g_initOk;
}

void WatchDirectInput(void* directInput) {
  if (!directInput || !Init()) return;
  std::lock_guard lock(g_diMutex);
  if (g_createDevice) return;
  void** vt = *reinterpret_cast<void***>(directInput);
  Hook(vt[3], &HookCreateDevice, reinterpret_cast<void**>(&g_createDevice), "DirectInput CreateDevice");
}

bool InstallRender(HWND gameWindow) {
  if (!Init()) return false;
  if (!HookD3D9()) return false;
  // The window the game draws to gets hooked from Present as well, in case it is a different one.
  WatchWindow(gameWindow);

  if (HMODULE user32 = GetModuleHandleW(L"user32.dll")) {
    HookMessagePump(user32);
    Hook(reinterpret_cast<void*>(GetProcAddress(user32, "SetCursorPos")), &HookSetCursorPos, reinterpret_cast<void**>(&g_setCursorPos), "SetCursorPos");
  }
  HookXInput();
  Log::Info("Render and input hooks are in");
  return true;
}

}  // namespace Hooks
