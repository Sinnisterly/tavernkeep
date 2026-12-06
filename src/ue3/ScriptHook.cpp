#include "ue3/ScriptHook.h"

#include <MinHook.h>
#include <intrin.h>

#include <atomic>
#include <mutex>

#include "core/Log.h"
#include "render/Hooks.h"
#include "ue3/Call.h"
#include "ue3/Layout.h"
#include "ue3/Mem.h"

namespace UE3::ScriptHook {
namespace {

constexpr uint32_t FUNC_Native = 0x400;

using ProcessInternalFn = void(__thiscall*)(uintptr_t self, uint8_t* stack, void* result);
ProcessInternalFn g_original = nullptr;

// FFrame holds Node (the function), Object, Code and Locals in a row. Where that row starts depends
// on the build, so it is found from the first calls: Node is a Function and Object is the caller.
std::atomic<int> g_nodeOffset{-1};
int g_discoverTries = 0;

// Watched functions in a small hash table keyed by the function's address, so the check on every
// script call is one or two compares. A function can have a few callbacks (two features may share it).
constexpr int kSlots = 1024, kCallbacksPerFunc = 4;
struct Entry {
  std::atomic<Obj> func{0};  // set last, so the hook never sees a half-filled entry
  std::atomic<Callback> cbs[kCallbacksPerFunc]{};
  std::atomic<bool> seen{false};
};
Entry g_table[kSlots];
std::atomic<bool> g_anyWatch{false};
std::mutex g_watchMutex;

// The frame's out parameter list and locals for the callback running right now. Each record is
// {Property, PropAddr, Next}: PropAddr is the caller's own variable, which the body writes to.
thread_local uintptr_t t_outParms = 0;
thread_local uint8_t* t_locals = nullptr;

int SlotFor(Obj func) { return (int)((func >> 4) & (kSlots - 1)); }

Entry* Lookup(Obj func) {
  for (int i = SlotFor(func), n = 0; n < kSlots; i = (i + 1) & (kSlots - 1), ++n) {
    Obj f = g_table[i].func.load(std::memory_order_acquire);
    if (f == func) return &g_table[i];
    if (!f) return nullptr;
  }
  return nullptr;
}

// The first few places that run script, logged once each. ProcessEvent is one of them. Seeing
// UObject::CallFunction there as well proves script-to-script calls come through this hook.
constexpr int kMaxCallers = 4;
uintptr_t g_callers[kMaxCallers];
std::atomic<int> g_callerCount{0};

void NoteCaller(uintptr_t from, uintptr_t self, uint8_t* stack, int nodeOff) {
  int n = g_callerCount.load(std::memory_order_relaxed);
  for (int i = 0; i < n; ++i)
    if (g_callers[i] == from) return;
  g_callers[n] = from;
  g_callerCount.store(n + 1, std::memory_order_relaxed);
  Obj node = *reinterpret_cast<uintptr_t*>(stack + nodeOff);
  Log::Info("Script hook: script runs from exe+0x%X (first one: %s on %s)", (unsigned)(from - Mem::ExeImage().begin),
            NameOf(node).c_str(), NameOf(self).c_str());
}

void FindFrameLayout(uintptr_t self, uint8_t* stack) {
  if (++g_discoverTries > 200) return;
  for (int off = 0; off <= 0x20; off += 4) {
    Obj node = Mem::Get<uintptr_t>((uintptr_t)stack + off);
    if (!node || Mem::Get<uintptr_t>((uintptr_t)stack + off + 4) != self) continue;
    if (NameOf(ClassOf(node)) != "Function") continue;
    g_nodeOffset = off;
    Log::Info("Script hook: frame has the function at +0x%X and the locals at +0x%X", off, off + 12);
    return;
  }
  if (g_discoverTries == 200) Log::Error("Script hook: could not read the script frame, watched functions won't fire");
}

// Every script function body in the game runs through here, so it has to stay this small.
void __fastcall HookProcessInternal(uintptr_t self, void*, uint8_t* stack, void* result) {
  int nodeOff = g_nodeOffset.load(std::memory_order_relaxed);
  if (nodeOff < 0) {
    FindFrameLayout(self, stack);
  } else {
    if (g_callerCount.load(std::memory_order_relaxed) < kMaxCallers)
      NoteCaller(reinterpret_cast<uintptr_t>(_ReturnAddress()), self, stack, nodeOff);
  }
  if (nodeOff >= 0 && g_anyWatch.load(std::memory_order_relaxed)) {
    Obj node = *reinterpret_cast<uintptr_t*>(stack + nodeOff);
    if (Entry* e = Lookup(node)) {
      if (!e->seen.exchange(true)) Log::Info("Script hook: first call to %s on %s", NameOf(node).c_str(), NameOf(self).c_str());
      uint8_t* locals = *reinterpret_cast<uint8_t**>(stack + nodeOff + 12);
      // PreviousFrame follows Locals. It is empty when the call came from native code.
      uintptr_t prev = *reinterpret_cast<uintptr_t*>(stack + nodeOff + 16);
      Obj caller = prev ? Mem::Get<uintptr_t>(prev + nodeOff) : 0;
      // OutParms comes after PreviousFrame. Kept for OutParam while the callbacks run.
      uintptr_t savedOut = t_outParms;
      uint8_t* savedLocals = t_locals;
      t_outParms = *reinterpret_cast<uintptr_t*>(stack + nodeOff + 20);
      t_locals = locals;
      bool skip = false;
      for (auto& slot : e->cbs)
        if (Callback cb = slot.load(std::memory_order_acquire)) skip |= cb(self, node, locals, result, caller);
      t_outParms = savedOut;
      t_locals = savedLocals;
      if (skip) return;
    }
  }
  g_original(self, stack, result);
}

// Script functions all point their native slot at ProcessInternal. Native ones point at their own code.
// So the slot is the one offset in UFunction where three script functions agree, a native one
// differs, and both are code in the game exe.
uintptr_t FindProcessInternal() {
  Obj scriptFns[] = {
      FindFunction(Find("DunDefPlayerController", "Class"), "RemoveBankedMana"),
      FindFunction(Find("DunDefHero", "Class"), "CheckPointAllocations"),
      FindFunction(Find("Controller", "Class", "Engine"), "GetHumanReadableName"),
  };
  Obj nativeFn = FindFunction(Find("Actor", "Class", "Engine"), "SetLocation");
  const auto& L = Layout::Get();
  for (Obj f : scriptFns)
    if (!f || (Mem::Get<uint32_t>(f + L.functionFlags) & FUNC_Native)) {
      Log::Error("Script hook: a test function is missing or native");
      return 0;
    }
  if (!nativeFn || !(Mem::Get<uint32_t>(nativeFn + L.functionFlags) & FUNC_Native)) {
    Log::Error("Script hook: Actor.SetLocation is missing or not native");
    return 0;
  }
  Obj functionClass = Find("Function", "Class", "Core");
  int size = Mem::Get<int32_t>(functionClass + L.propertySize);
  Mem::Range exe = Mem::ExeImage();
  uintptr_t found = 0;
  int matches = 0;
  for (int off = (int)L.functionFlags + 4; off + 4 <= size; off += 4) {
    uintptr_t v = Mem::Get<uintptr_t>(scriptFns[0] + off);
    if (!exe.Has(v)) continue;
    if (Mem::Get<uintptr_t>(scriptFns[1] + off) != v || Mem::Get<uintptr_t>(scriptFns[2] + off) != v) continue;
    uintptr_t nv = Mem::Get<uintptr_t>(nativeFn + off);
    if (nv == v || !exe.Has(nv)) continue;
    found = v;
    ++matches;
    Log::Info("Script hook: UFunction native slot at +0x%X, ProcessInternal at exe+0x%X", off, (unsigned)(v - exe.begin));
  }
  if (matches != 1) {
    Log::Error("Script hook: found %d places that look like ProcessInternal, need exactly 1", matches);
    return 0;
  }
  return found;
}

}  // namespace

uint8_t* OutParam(int offset) {
  uintptr_t off = Layout::Get().offset;
  for (uintptr_t rec = t_outParms, n = 0; rec && n < 32; rec = Mem::Get<uintptr_t>(rec + 8), ++n) {
    Obj prop = Mem::Get<uintptr_t>(rec);
    if (prop && off && Mem::Get<int32_t>(prop + off) == offset) return reinterpret_cast<uint8_t*>(Mem::Get<uintptr_t>(rec + 4));
  }
  return t_locals ? t_locals + offset : nullptr;
}

bool Install() {
  uintptr_t target = FindProcessInternal();
  if (!target) return false;
  if (!Hooks::Init() || MH_CreateHook(reinterpret_cast<void*>(target), reinterpret_cast<void*>(&HookProcessInternal),
                                      reinterpret_cast<void**>(&g_original)) != MH_OK ||
      MH_EnableHook(reinterpret_cast<void*>(target)) != MH_OK) {
    Log::Error("Script hook: could not hook ProcessInternal");
    return false;
  }
  Log::Info("Script hook is in");
  return true;
}

bool WatchFunction(Obj func, Callback cb) {
  if (!func || !cb) return false;
  std::lock_guard lock(g_watchMutex);
  int i = SlotFor(func);
  for (int n = 0; n < kSlots; i = (i + 1) & (kSlots - 1), ++n) {
    Obj f = g_table[i].func.load();
    if (f && f != func) continue;
    Entry& e = g_table[i];
    for (auto& slot : e.cbs) {
      if (slot.load() == cb) return true;
      if (!slot.load()) {
        slot.store(cb, std::memory_order_release);
        if (!f) e.func.store(func, std::memory_order_release);
        g_anyWatch = true;
        return true;
      }
    }
    Log::Error("Script hook: too many callbacks on %s", NameOf(func).c_str());
    return false;
  }
  Log::Error("Script hook: watch table is full");
  return false;
}

bool Watch(const char* className, const char* funcName, Callback cb) {
  Obj func = FindFunction(Find(className, "Class"), funcName);
  if (!func) {
    Log::Warn("Script hook: %s.%s not found", className, funcName);
    return false;
  }
  return WatchFunction(func, cb);
}

int WatchAll(const char* baseClass, const char* funcName, Callback cb) {
  Obj base = Find(baseClass, "Class");
  Obj classClass = Find("Class", "Class", "Core");
  if (!base || !classClass) return 0;
  const auto& L = Layout::Get();
  int count = 0;
  for (int i = 0, n = ObjectCount(); i < n; ++i) {
    Obj cls = ObjectAt(i);
    if (!cls || ClassOf(cls) != classClass) continue;
    bool derived = false;
    for (Obj c = cls; c && !derived; c = Mem::Get<uintptr_t>(c + L.superField)) derived = (c == base);
    if (!derived) continue;
    // Only the class's own copy. A class that doesn't override it shares its parent's, already counted.
    for (Obj f = Mem::Get<uintptr_t>(cls + L.children); f; f = Mem::Get<uintptr_t>(f + L.fieldNext))
      if (NameOf(f) == funcName && NameOf(ClassOf(f)) == "Function") { count += WatchFunction(f, cb) ? 1 : 0; break; }
  }
  if (!count) Log::Warn("Script hook: no %s found under %s", funcName, baseClass);
  return count;
}

}  // namespace UE3::ScriptHook
