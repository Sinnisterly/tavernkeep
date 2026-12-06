#include "ue3/GameThread.h"

#include <MinHook.h>

#include <atomic>
#include <mutex>
#include <vector>

#include "core/Log.h"
#include "render/Hooks.h"
#include "ue3/Call.h"
#include "ue3/Layout.h"
#include "ue3/Mem.h"

namespace UE3::GameThread {
namespace {

using ProcessEventFn = void(__thiscall*)(uintptr_t self, uintptr_t func, void* params, void* result);
ProcessEventFn g_original = nullptr;

int g_playerTickName = -1;
int g_playerOffset = -1;  // PlayerController.Player
Obj g_localPlayerClass = 0;
std::atomic<Obj> g_controller{0};
std::atomic<bool> g_running{false};

std::atomic<void (*)()> g_onTick{nullptr};
std::mutex g_queueMutex;
std::vector<std::function<void()>> g_queue;

// Remote players' controllers tick on the host too. Ours is the one whose Player is a LocalPlayer.
bool IsLocal(Obj controller) {
  Obj player = Mem::Get<uintptr_t>(controller + g_playerOffset);
  if (!player) return false;
  Obj cls = ClassOf(player);
  for (int depth = 0; cls && depth < 16; cls = Mem::Get<uintptr_t>(cls + Layout::Get().superField), ++depth)
    if (cls == g_localPlayerClass) return true;
  return false;
}

void OnPlayerTick(Obj controller) {
  if (controller != g_controller.load()) {
    if (!IsLocal(controller)) return;
    g_controller = controller;
    Log::Info("Game thread found: local player %s", NameOf(controller).c_str());
  }
  g_running = true;
  std::vector<std::function<void()>> work;
  {
    std::lock_guard lock(g_queueMutex);
    work.swap(g_queue);
  }
  for (auto& task : work) task();
  if (auto fn = g_onTick.load()) fn();
}

// Runs for every event and script call the engine makes from native code, thousands per frame,
// so the check has to stay this small. func is always a live UFunction here.
void __fastcall HookProcessEvent(uintptr_t self, void*, uintptr_t func, void* params, void* result) {
  if (*reinterpret_cast<int32_t*>(func + Off::Name) == g_playerTickName) OnPlayerTick(self);
  g_original(self, func, params, result);
}

}  // namespace

bool Install() {
  const auto& L = Layout::Get();
  Obj objectDefault = Find("Default__Object", "Object", "Core");
  Obj pcClass = Find("PlayerController", "Class", "Engine");
  g_localPlayerClass = Find("LocalPlayer", "Class", "Engine");
  g_playerTickName = FindName("PlayerTick");
  g_playerOffset = pcClass ? Layout::PropertyOffset(pcClass, "Player") : -1;
  if (L.processEventSlot < 0 || !objectDefault || !g_localPlayerClass || g_playerTickName < 0 || g_playerOffset < 0) {
    Log::Error("Game thread: missing pieces (ProcessEvent slot %d, LocalPlayer %p, PlayerTick name %d, Player offset %d)",
               L.processEventSlot, (void*)g_localPlayerClass, g_playerTickName, g_playerOffset);
    return false;
  }
  void* target = reinterpret_cast<void*>(Mem::Get<uintptr_t>(Mem::Get<uintptr_t>(objectDefault) + L.processEventSlot * 4));
  if (!Hooks::Init() || MH_CreateHook(target, reinterpret_cast<void*>(&HookProcessEvent), reinterpret_cast<void**>(&g_original)) != MH_OK ||
      MH_EnableHook(target) != MH_OK) {
    Log::Error("Game thread: could not hook ProcessEvent");
    return false;
  }
  Log::Info("ProcessEvent is hooked, waiting for the local player to tick");
  return true;
}

void Post(std::function<void()> task) {
  std::lock_guard lock(g_queueMutex);
  g_queue.push_back(std::move(task));
}

void OnTick(void (*fn)()) { g_onTick = fn; }

bool Running() { return g_running; }

Obj LocalController() { return g_controller; }

}  // namespace UE3::GameThread
