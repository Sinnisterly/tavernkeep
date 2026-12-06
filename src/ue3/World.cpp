#include "ue3/World.h"

#include <windows.h>

#include <map>
#include <string>
#include <unordered_map>

#include "core/Log.h"
#include "ue3/GameThread.h"
#include "ue3/Layout.h"
#include "ue3/Mem.h"
#include "ue3/Prop.h"

namespace UE3 {

void Prop::Resolve() {
  if (tried_) return;
  tried_ = true;
  Obj cls = Find(cls_, "Class");
  Obj p = cls ? Layout::FindProperty(cls, name_) : 0;
  if (!p) {
    Log::Warn("Property %s.%s not found", cls_, name_);
    return;
  }
  off_ = Mem::Get<int32_t>(p + Layout::Get().offset);
  if (NameOf(ClassOf(p)) == "BoolProperty") mask_ = Mem::Get<uint32_t>(p + Layout::Get().boolMask);
}

namespace World {
namespace {


struct Category {
  Obj cls = 0;
  int bit = 0;
  std::vector<Obj> actors;
};
std::map<std::string, Category> g_categories;
std::unordered_map<Obj, uint32_t> g_classBits;  // which categories each class belongs to
Obj g_levelClass = 0;
ULONGLONG g_lastScan = 0;
bool g_dirty = true;

uint32_t BitsFor(Obj cls) {
  auto it = g_classBits.find(cls);
  if (it != g_classBits.end()) return it->second;
  uint32_t bits = 0;
  for (auto& [name, cat] : g_categories)
    for (Obj c = cls; c; c = Mem::Get<uintptr_t>(c + Layout::Get().superField))
      if (c == cat.cls) { bits |= 1u << cat.bit; break; }
  g_classBits[cls] = bits;
  return bits;
}

struct RawArray {
  uint32_t data;
  int32_t num, max;
};

// Each loaded level keeps a list of its actors right after the UObject header, with the level's
// WorldInfo first. The offset isn't in the class info, so it is found once by looking for that.
int g_actorsOffset = -1;
bool g_actorsSearched = false;

int ActorsOffset(Obj level) {
  if (g_actorsSearched) return g_actorsOffset;
  g_actorsSearched = true;
  Obj objectClass = Find("Object", "Class", "Core");
  Obj worldInfoClass = Find("WorldInfo", "Class", "Engine");
  int start = objectClass ? Mem::Get<int32_t>(objectClass + Layout::Get().propertySize) : 0;
  if (start <= 0 || !worldInfoClass) return -1;
  for (int off = start; off <= start + 0x40; off += 4) {
    RawArray a = Mem::Get<RawArray>(level + off);
    if (!a.data || a.num <= 0 || a.num > 1000000 || a.max < a.num) continue;
    if (IsA(Mem::Get<uint32_t>(a.data), worldInfoClass)) {
      g_actorsOffset = off;
      Log::Info("World: level actor list at +0x%X", off);
      return off;
    }
  }
  Log::Warn("World: level actor list not found, falling back to the full object list");
  return -1;
}

// The persistent level (your controller lives there) and every streamed-in level.
std::vector<Obj> Levels() {
  static Prop worldInfo("Actor", "WorldInfo"), streaming("WorldInfo", "StreamingLevels"), loaded("LevelStreaming", "LoadedLevel");
  std::vector<Obj> out;
  Obj pc = GameThread::LocalController();
  if (!pc) return out;
  Obj persistent = OuterOf(pc);
  if (ClassOf(persistent) != g_levelClass) return out;
  out.push_back(persistent);
  Obj wi = worldInfo.Get<Obj>(pc);
  RawArray a = wi && streaming.Ok() ? Mem::Get<RawArray>(wi + streaming.Offset()) : RawArray{};
  for (int i = 0; a.data && i < a.num && i < 512; ++i) {
    Obj level = loaded.Get<Obj>(Mem::Get<uint32_t>(a.data + i * 4));
    if (level && level != persistent && ClassOf(level) == g_levelClass) out.push_back(level);
  }
  return out;
}

void Add(Obj o) {
  uint32_t bits = BitsFor(ClassOf(o));
  if (!bits) return;
  for (auto& [name, cat] : g_categories)
    if (bits & (1u << cat.bit)) cat.actors.push_back(o);
}

// Reads the levels' own actor lists, a few thousand entries. Walking every object (200k or so)
// took 15 to 30 ms, which showed as a hitch each time it ran.
bool ScanLevels() {
  std::vector<Obj> levels = Levels();
  if (levels.empty() || ActorsOffset(levels[0]) < 0) return false;
  for (Obj level : levels) {
    RawArray a = Mem::Get<RawArray>(level + g_actorsOffset);
    if (!a.data || a.num <= 0 || a.num > 1000000) continue;
    std::vector<uint32_t> raw(a.num);
    if (!Mem::Read(a.data, raw.data(), a.num * 4)) continue;
    for (uint32_t o : raw)
      if (o) Add(o);
  }
  return true;
}

void ScanAllObjects() {
  int n = ObjectCount();
  for (int i = 0; i < n; ++i) {
    Obj o = ObjectAt(i);
    if (!o || !BitsFor(ClassOf(o))) continue;
    // Archetypes and class defaults are objects of these classes too, but they don't live in a level.
    if (ClassOf(OuterOf(o)) != g_levelClass) continue;
    Add(o);
  }
}

void Scan() {
  ULONGLONG started = GetTickCount64();
  for (auto& [name, cat] : g_categories) cat.actors.clear();
  if (!g_levelClass) g_levelClass = Find("Level", "Class", "Engine");
  if (!ScanLevels()) {
    for (auto& [name, cat] : g_categories) cat.actors.clear();
    ScanAllObjects();
  }
  g_lastScan = GetTickCount64();
  g_dirty = false;
  static ULONGLONG lastWarn = 0;
  if (g_lastScan - started >= 4 && g_lastScan - lastWarn > 10000) {
    lastWarn = g_lastScan;
    Log::Warn("Slow: actor scan took %llu ms", g_lastScan - started);
  }
}

}  // namespace

bool IsA(Obj o, Obj cls) {
  for (Obj c = o ? ClassOf(o) : 0; c; c = Mem::Get<uintptr_t>(c + Layout::Get().superField))
    if (c == cls) return true;
  return false;
}

bool Alive(Obj actor) {
  static Prop deleteMe("Actor", "bDeleteMe");
  if (!actor) return false;
  int index = Mem::Get<int32_t>(actor + Off::Index, -1);
  return index >= 0 && ObjectAt(index) == actor && !deleteMe.GetBool(actor);
}

std::vector<Obj> All(const char* className) {
  auto it = g_categories.find(className);
  if (it == g_categories.end()) {
    Obj cls = Find(className, "Class");
    if (!cls || g_categories.size() >= 32) {
      Log::Warn("World: can't list %s", className);
      g_categories[className] = {};  // remember the miss
      return {};
    }
    Category c;
    c.cls = cls;
    c.bit = (int)g_categories.size();
    it = g_categories.emplace(className, c).first;
    g_classBits.clear();
    g_dirty = true;
  }
  if (!it->second.cls) return {};
  if (g_dirty || GetTickCount64() - g_lastScan > 1000) Scan();
  std::vector<Obj> out;
  out.reserve(it->second.actors.size());
  for (Obj a : it->second.actors)
    if (Alive(a)) out.push_back(a);
  return out;
}

}  // namespace World
}  // namespace UE3
