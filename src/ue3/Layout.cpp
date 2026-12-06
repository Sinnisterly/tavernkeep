#include "ue3/Layout.h"

#include <string>
#include <vector>

#include "core/Log.h"
#include "ue3/Core.h"
#include "ue3/Mem.h"

namespace UE3::Layout {
namespace {

Offsets g_off;
// Start right after UObject (0x3C): older UE3 builds keep SuperField inside UField.
constexpr uintptr_t kScanFrom = 0x3C, kScanTo = 0x120;

// UE3 function flags we use to spot FunctionFlags.
constexpr uint32_t FUNC_Net = 0x40;
constexpr uint32_t FUNC_NetServer = 0x200000;
constexpr uint32_t FUNC_NetClient = 0x1000000;

bool FindSuper(Obj object, Obj actor, Obj pawn) {
  for (uintptr_t off = kScanFrom; off < kScanTo; off += 4) {
    if (Mem::Get<uintptr_t>(actor + off) == object && Mem::Get<uintptr_t>(pawn + off) == actor) {
      g_off.superField = off;
      // When SuperField sits at 0x3C it is part of UField, and Next follows it.
      g_off.fieldNext = (off == 0x3C) ? 0x40 : 0x3C;
      return true;
    }
  }
  return false;
}

// The first child of a class is a field whose Outer is that class. Check two classes to be sure.
bool FindChildren(Obj a, Obj b) {
  for (uintptr_t off = kScanFrom; off < kScanTo; off += 4) {
    if (off == g_off.superField || off == g_off.fieldNext) continue;
    bool ok = true;
    for (Obj cls : {a, b}) {
      Obj first = Mem::Get<uintptr_t>(cls + off);
      if (!first || OuterOf(first) != cls) { ok = false; break; }
    }
    if (ok) { g_off.children = off; return true; }
  }
  return false;
}

// Object is 0x3C bytes per Object.uc. Field adds Next (and SuperField on older builds).
bool FindPropertySize(Obj object, Obj field) {
  for (uintptr_t off = kScanFrom; off < kScanTo; off += 4) {
    if (Mem::Get<int32_t>(object + off) == 0x3C && Mem::Get<int32_t>(field + off) == (int32_t)g_off.fieldNext + 4) {
      g_off.propertySize = off;
      return true;
    }
  }
  return false;
}

Obj ChildNamed(Obj cls, const char* name) {
  for (Obj f = Mem::Get<uintptr_t>(cls + g_off.children); f; f = Mem::Get<uintptr_t>(f + g_off.fieldNext))
    if (NameOf(f) == name) return f;
  return 0;
}

// Object.Outer is at 0x28 and Object.Class at 0x34. Object.Class is 4 bytes, Object.ObjectFlags is 8.
bool FindPropertyOffsets(Obj object) {
  Obj outerProp = ChildNamed(object, "Outer");
  Obj classProp = ChildNamed(object, "Class");
  Obj flagsProp = ChildNamed(object, "ObjectFlags");
  if (!outerProp || !classProp || !flagsProp) return false;
  for (uintptr_t off = kScanFrom; off < kScanTo; off += 4) {
    if (!g_off.offset && Mem::Get<int32_t>(outerProp + off) == 0x28 && Mem::Get<int32_t>(classProp + off) == 0x34)
      g_off.offset = off;
    if (!g_off.elementSize && Mem::Get<int32_t>(classProp + off) == 4 && Mem::Get<int32_t>(flagsProp + off) == 8)
      g_off.elementSize = off;
  }
  // ArrayDim sits just before ElementSize in UE3, and is 1 for both of these.
  if (g_off.elementSize && Mem::Get<int32_t>(classProp + g_off.elementSize - 4) == 1)
    g_off.arrayDim = g_off.elementSize - 4;
  return g_off.offset && g_off.elementSize && g_off.arrayDim;
}

// Server* functions carry Net and NetServer; Client* functions carry Net and NetClient.
bool FindFunctionFlags() {
  std::vector<Obj> server, client;
  int n = ObjectCount();
  for (int i = 0; i < n && (server.size() < 40 || client.size() < 40); ++i) {
    Obj o = ObjectAt(i);
    if (!o || NameOf(ClassOf(o)) != "Function") continue;
    std::string name = NameOf(o);
    if (name.rfind("Server", 0) == 0 && server.size() < 40) server.push_back(o);
    if (name.rfind("Client", 0) == 0 && client.size() < 40) client.push_back(o);
  }
  if (server.size() < 10 || client.size() < 10) return false;
  for (uintptr_t off = kScanFrom; off < 0x100; off += 4) {
    int s = 0, c = 0;
    for (Obj f : server) s += (Mem::Get<uint32_t>(f + off) & (FUNC_Net | FUNC_NetServer)) == (FUNC_Net | FUNC_NetServer);
    for (Obj f : client) c += (Mem::Get<uint32_t>(f + off) & (FUNC_Net | FUNC_NetClient)) == (FUNC_Net | FUNC_NetClient);
    // A few functions are just named Server* without being RPCs, so allow some misses.
    if (s * 10 >= (int)server.size() * 8 && c * 10 >= (int)client.size() * 8) {
      g_off.functionFlags = off;
      return true;
    }
  }
  return false;
}

// ServerExecRPC's fields are all parameters (CPF_Parm 0x80). The first one is required and the
// last one is optional (CPF_OptionalParm 0x10), which tells the flags apart from other fields.
bool FindPropertyFlags() {
  Obj fn = Find("ServerExecRPC", "Function", "DunDefPlayerController");
  if (!fn) return false;
  Obj first = Mem::Get<uintptr_t>(fn + g_off.children), last = first;
  int count = 0;
  for (Obj f = first; f; f = Mem::Get<uintptr_t>(f + g_off.fieldNext), ++count) last = f;
  if (count < 2) return false;
  for (uintptr_t off = g_off.elementSize + 4; off < 0x80; off += 4) {
    uint32_t a = Mem::Get<uint32_t>(first + off), b = Mem::Get<uint32_t>(last + off);
    if ((a & 0x80) && !(a & 0x10) && (b & 0x90) == 0x90) {
      g_off.propertyFlags = off;
      return true;
    }
  }
  return false;
}

// A bool's bit mask comes right after the UProperty fields, so its offset is the size of Property.
bool FindBoolMask(Obj property) {
  g_off.boolMask = Mem::Get<int32_t>(property + g_off.propertySize);
  Obj useFpv = ChildNamed(Find("DunDefPlayerController", "Class"), "bUseFPV");
  if (!useFpv) return g_off.boolMask != 0;
  uint32_t mask = Mem::Get<uint32_t>(useFpv + g_off.boolMask);
  return mask && (mask & (mask - 1)) == 0;  // exactly one bit set
}

// AActor::ProcessEvent is a short gate (has play begun, not collecting garbage) that calls
// UObject::ProcessEvent with the same 3 arguments and returns with "ret 0xC". So we look for the
// one vtable slot where Actor's function calls Object's function from that same slot.
bool FindProcessEvent() {
  Obj objectDefault = Find("Default__Object", "Object", "Core");
  Obj actorDefault = Find("Default__Actor", "Actor", "Engine");
  if (!objectDefault || !actorDefault) return false;
  uintptr_t objectVt = Mem::Get<uintptr_t>(objectDefault);
  uintptr_t actorVt = Mem::Get<uintptr_t>(actorDefault);
  int found = -1;
  for (int i = 0; i < 200; ++i) {
    uintptr_t mine = Mem::Get<uintptr_t>(actorVt + i * 4);
    uintptr_t super = Mem::Get<uintptr_t>(objectVt + i * 4);
    if (!mine || !super || mine == super) continue;
    uint8_t code[0x60] = {};
    if (!Mem::Read(mine, code, sizeof code)) continue;
    bool calls = false, ret12 = false;
    for (size_t j = 0; j + 5 <= sizeof code; ++j) {
      if (code[j] == 0xE8 && mine + j + 5 + *reinterpret_cast<int32_t*>(code + j + 1) == super) calls = true;
      if (code[j] == 0xC2 && code[j + 1] == 0x0C && code[j + 2] == 0x00) ret12 = true;
    }
    if (calls && ret12) {
      if (found != -1) return false;  // more than one match means the check is not good enough
      found = i;
    }
  }
  g_off.processEventSlot = found;
  return found != -1;
}

}  // namespace

bool Discover() {
  Obj object = Find("Object", "Class", "Core");
  Obj field = Find("Field", "Class", "Core");
  Obj actor = Find("Actor", "Class", "Engine");
  Obj pawn = Find("Pawn", "Class", "Engine");
  if (!object || !field || !actor || !pawn) {
    Log::Error("Layout: base classes not found (Object %p, Field %p, Actor %p, Pawn %p)", (void*)object, (void*)field, (void*)actor, (void*)pawn);
    return false;
  }
  bool ok = true;
  auto step = [&](bool found, const char* what) {
    if (!found) { Log::Error("Layout: could not find %s", what); ok = false; }
  };
  step(FindSuper(object, actor, pawn), "SuperField");
  if (ok) step(FindChildren(object, actor), "Children");
  if (ok) step(FindPropertySize(object, field), "PropertySize");
  if (ok) step(FindPropertyOffsets(object), "property Offset, ElementSize and ArrayDim");
  if (ok) step(FindFunctionFlags(), "FunctionFlags");
  if (ok) step(FindPropertyFlags(), "PropertyFlags");
  if (ok) step(FindBoolMask(Find("Property", "Class", "Core")), "BoolProperty bit mask");
  if (ok) step(FindProcessEvent(), "the ProcessEvent vtable slot");
  if (ok) {
    Log::Info("Layout: SuperField 0x%X, Next 0x%X, Children 0x%X, PropertySize 0x%X", g_off.superField, g_off.fieldNext, g_off.children, g_off.propertySize);
    Log::Info("Layout: ArrayDim 0x%X, ElementSize 0x%X, Offset 0x%X, FunctionFlags 0x%X", g_off.arrayDim, g_off.elementSize, g_off.offset, g_off.functionFlags);
    uintptr_t pe = Mem::Get<uintptr_t>(Mem::Get<uintptr_t>(Find("Default__Object", "Object", "Core")) + g_off.processEventSlot * 4);
    Log::Info("Layout: PropertyFlags 0x%X, BoolMask 0x%X, ProcessEvent slot %d (exe+0x%X)", g_off.propertyFlags, g_off.boolMask, g_off.processEventSlot,
              (unsigned)(pe - Mem::ExeImage().begin));
  }
  return ok;
}

const Offsets& Get() { return g_off; }

Obj FindProperty(Obj cls, const char* name) {
  for (int depth = 0; cls && depth < 32; cls = Mem::Get<uintptr_t>(cls + g_off.superField), ++depth)
    if (Obj f = ChildNamed(cls, name)) return f;
  return 0;
}

int PropertyOffset(Obj cls, const char* name) {
  for (int depth = 0; cls && depth < 32; cls = Mem::Get<uintptr_t>(cls + g_off.superField), ++depth)
    if (Obj f = ChildNamed(cls, name)) return Mem::Get<int32_t>(f + g_off.offset);
  return -1;
}

}  // namespace UE3::Layout
