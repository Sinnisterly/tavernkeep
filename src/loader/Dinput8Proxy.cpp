// Passes every dinput8 call through to the real Windows DLL.
// The game imports DINPUT8.dll directly, so Windows loads this file from the game folder first.
#include <windows.h>
#include <unknwn.h>

#include <mutex>
#include <string>

#include "core/Log.h"
#include "render/Hooks.h"

namespace {

HMODULE g_real = nullptr;
std::once_flag g_loadOnce;

void LoadReal() {
  std::call_once(g_loadOnce, [] {
    // For a 32-bit game on 64-bit Windows this is SysWOW64, which is the folder we want.
    wchar_t dir[MAX_PATH]{};
    GetSystemDirectoryW(dir, MAX_PATH);
    std::wstring path = std::wstring(dir) + L"\\dinput8.dll";
    g_real = LoadLibraryW(path.c_str());
    if (!g_real) Log::Error("Could not load the real dinput8.dll from %ls (error %lu)", path.c_str(), GetLastError());
  });
}

template <typename Fn>
Fn Real(const char* name) {
  LoadReal();
  return g_real ? reinterpret_cast<Fn>(GetProcAddress(g_real, name)) : nullptr;
}

}  // namespace

extern "C" {

HRESULT WINAPI DirectInput8Create(HINSTANCE inst, DWORD version, REFIID riid, LPVOID* out, LPUNKNOWN outer) {
  using Fn = HRESULT(WINAPI*)(HINSTANCE, DWORD, REFIID, LPVOID*, LPUNKNOWN);
  static Fn fn = Real<Fn>("DirectInput8Create");
  if (!fn) return E_FAIL;
  HRESULT hr = fn(inst, version, riid, out, outer);
  if (SUCCEEDED(hr) && out && *out) Hooks::WatchDirectInput(*out);
  return hr;
}

HRESULT WINAPI DllCanUnloadNow() {
  using Fn = HRESULT(WINAPI*)();
  static Fn fn = Real<Fn>("DllCanUnloadNow");
  return fn ? fn() : S_FALSE;
}

HRESULT WINAPI DllGetClassObject(REFCLSID clsid, REFIID riid, LPVOID* out) {
  using Fn = HRESULT(WINAPI*)(REFCLSID, REFIID, LPVOID*);
  static Fn fn = Real<Fn>("DllGetClassObject");
  return fn ? fn(clsid, riid, out) : CLASS_E_CLASSNOTAVAILABLE;
}

HRESULT WINAPI DllRegisterServer() {
  using Fn = HRESULT(WINAPI*)();
  static Fn fn = Real<Fn>("DllRegisterServer");
  return fn ? fn() : E_FAIL;
}

HRESULT WINAPI DllUnregisterServer() {
  using Fn = HRESULT(WINAPI*)();
  static Fn fn = Real<Fn>("DllUnregisterServer");
  return fn ? fn() : E_FAIL;
}

// Returns a pointer to the joystick data format in the real DLL.
LPCVOID WINAPI GetdfDIJoystick() {
  using Fn = LPCVOID(WINAPI*)();
  static Fn fn = Real<Fn>("GetdfDIJoystick");
  return fn ? fn() : nullptr;
}

}  // extern "C"
