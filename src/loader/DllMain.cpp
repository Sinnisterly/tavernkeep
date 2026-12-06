#include <windows.h>

#include "core/Config.h"
#include "core/Log.h"
#include "core/Paths.h"
#include "core/StartupReport.h"
#include "features/Feature.h"
#include "render/Hooks.h"
#include "ue3/Core.h"
#include "ue3/Dumper.h"
#include "ue3/Game.h"
#include "ue3/GameThread.h"
#include "ue3/ScriptHook.h"
#include "ue3/Layout.h"
#include "ue3/Mem.h"

namespace {

bool WaitForWindow() {
  for (int i = 0; i < 120; ++i) {
    if (FindWindowW(L"LaunchUnrealUWindowsClient", nullptr)) return true;
    Sleep(500);
  }
  return false;
}

// The object list keeps growing while the game loads. Wait until it holds still for a few seconds.
bool WaitForEngine() {
  for (int i = 0; i < 90; ++i) {
    if (UE3::FindGlobals()) break;
    Sleep(1000);
  }
  if (!UE3::ObjectsAddr() || !UE3::NamesAddr()) {
    Log::Error("Engine lists not found (objects %p, names %p)", (void*)UE3::ObjectsAddr(), (void*)UE3::NamesAddr());
    return false;
  }
  int last = -1, still = 0;
  for (int i = 0; i < 60 && still < 3; ++i) {
    int n = UE3::ObjectCount();
    still = (n == last) ? still + 1 : 0;
    last = n;
    Sleep(2000);
  }
  auto base = Mem::ExeImage().begin;
  Log::Info("Object list at exe+0x%X, %d objects", UE3::ObjectsAddr() - base, UE3::ObjectCount());
  Log::Info("Name list at exe+0x%X, %d names", UE3::NamesAddr() - base, UE3::NameCount());
  return true;
}

// Runs off the loader lock.
DWORD WINAPI Boot(LPVOID) {
  Log::Open();
  StartupReport::Write();
  Config::Load();
  if (WaitForWindow()) {
    Log::Info("Game window is up");
    // The menu can open before the engine lists are found. It just shows less until then.
    Hooks::InstallRender(FindWindowW(L"LaunchUnrealUWindowsClient", nullptr));
  } else {
    Log::Info("Game window not seen after 60 s");
  }

  if (!WaitForEngine()) return 0;
  if (!UE3::Layout::Discover()) return 0;
  UE3::Game::SetReady();
  UE3::GameThread::Install();
  UE3::ScriptHook::Install();
  Feat::Start();
  if (Config::Get().dumpClasses) {
    UE3::Dumper::Run(Paths::DataDir() + L"\\TavernkeepDump");
    Log::Info("Class dump done.");
  }
  return 0;
}

}  // namespace

BOOL WINAPI DllMain(HINSTANCE self, DWORD reason, LPVOID) {
  if (reason == DLL_PROCESS_ATTACH) {
    DisableThreadLibraryCalls(self);
    if (HANDLE t = CreateThread(nullptr, 0, Boot, nullptr, 0, nullptr)) CloseHandle(t);
  }
  return TRUE;
}
