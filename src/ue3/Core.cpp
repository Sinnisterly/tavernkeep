#include "ue3/Core.h"

#include <windows.h>

#include <cstring>
#include <mutex>
#include <unordered_map>

#include "core/Log.h"
#include "ue3/Mem.h"

namespace UE3 {
namespace {

// A UE3 TArray: data pointer, count, capacity.
struct RawArray {
  uintptr_t data;
  int32_t num;
  int32_t max;
};

uintptr_t g_objects = 0;  // address of the TArray<UObject*>
uintptr_t g_names = 0;    // address of the TArray<FNameEntry*>
int g_nameTextOffset = -1;

RawArray ArrayAt(uintptr_t addr) { return Mem::Get<RawArray>(addr); }

// Object list check: most of the first 64 slots hold objects whose vtable is in the exe
// and whose own index matches the slot.
bool LooksLikeObjects(uintptr_t addr, const Mem::Range& exe) {
  RawArray a = ArrayAt(addr);
  if (a.num < 20000 || a.num > 4000000 || a.max < a.num || (a.data & 3) || exe.Has(a.data)) return false;
  int good = 0;
  for (int i = 0; i < 64; ++i) {
    uintptr_t o = Mem::Get<uintptr_t>(a.data + i * 4);
    if (!o) continue;
    if (!exe.Has(Mem::Get<uintptr_t>(o))) return false;
    if (Mem::Get<int32_t>(o + Off::Index, -1) != i) return false;
    ++good;
  }
  return good >= 32;
}

// Where an FNameEntry keeps its text. UE3 keeps flags and links in front of it.
int FindNoneOffset(uintptr_t entry) {
  char buf[0x40];
  if (!Mem::Read(entry, buf, sizeof buf)) return -1;
  for (int off = 0x4; off <= 0x20; off += 4)
    if (std::memcmp(buf + off, "None", 5) == 0) return off;
  return -1;
}

// Name list check: entry 0 is "None" and entry 1 is a real word too.
bool LooksLikeNames(uintptr_t addr, const Mem::Range& exe) {
  RawArray a = ArrayAt(addr);
  if (a.num < 1000 || a.num > 4000000 || a.max < a.num || (a.data & 3) || exe.Has(a.data)) return false;
  uintptr_t e0 = Mem::Get<uintptr_t>(a.data);
  int off = FindNoneOffset(e0);
  if (off < 0) return false;
  uintptr_t e1 = Mem::Get<uintptr_t>(a.data + 4);
  char c = Mem::Get<char>(e1 + off);
  if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'))) return false;
  g_nameTextOffset = off;
  return true;
}

// Walks the exe's writable sections, where engine globals live.
template <typename Pred>
uintptr_t ScanData(Pred pred) {
  Mem::Range exe = Mem::ExeImage();
  auto dos = reinterpret_cast<IMAGE_DOS_HEADER*>(exe.begin);
  auto nt = reinterpret_cast<IMAGE_NT_HEADERS*>(exe.begin + dos->e_lfanew);
  auto sec = IMAGE_FIRST_SECTION(nt);
  for (int s = 0; s < nt->FileHeader.NumberOfSections; ++s, ++sec) {
    if (!(sec->Characteristics & IMAGE_SCN_MEM_WRITE)) continue;
    uintptr_t from = exe.begin + sec->VirtualAddress;
    uintptr_t to = from + sec->Misc.VirtualSize - sizeof(RawArray);
    for (uintptr_t a = from; a < to; a += 4)
      if (pred(a, exe)) return a;
  }
  return 0;
}

}  // namespace

bool FindGlobals() {
  if (!g_objects) g_objects = ScanData(LooksLikeObjects);
  if (!g_names) g_names = ScanData(LooksLikeNames);
  return g_objects && g_names;
}

uintptr_t ObjectsAddr() { return g_objects; }
uintptr_t NamesAddr() { return g_names; }

int ObjectCount() { return g_objects ? ArrayAt(g_objects).num : 0; }

Obj ObjectAt(int i) {
  RawArray a = ArrayAt(g_objects);
  if (i < 0 || i >= a.num) return 0;
  return Mem::Get<uintptr_t>(a.data + i * 4);
}

int NameCount() { return g_names ? ArrayAt(g_names).num : 0; }

std::string NameText(int index) {
  RawArray a = ArrayAt(g_names);
  if (index < 0 || index >= a.num) return "?";
  uintptr_t e = Mem::Get<uintptr_t>(a.data + index * 4);
  char buf[128]{};
  if (!e || !Mem::Read(e + g_nameTextOffset, buf, sizeof buf - 1)) return "?";
  return buf;
}

std::string NameOf(Obj o) {
  int32_t idx = Mem::Get<int32_t>(o + Off::Name, -1);
  int32_t num = Mem::Get<int32_t>(o + Off::Name + 4, 0);
  std::string s = NameText(idx);
  // UE3 stores "Foo_3" as name "Foo" with number 4.
  if (num > 0) s += "_" + std::to_string(num - 1);
  return s;
}

Obj ClassOf(Obj o) { return Mem::Get<uintptr_t>(o + Off::Class); }
Obj OuterOf(Obj o) { return Mem::Get<uintptr_t>(o + Off::Outer); }

std::string PathOf(Obj o) {
  std::string s = NameOf(o);
  for (Obj outer = OuterOf(o); outer; outer = OuterOf(outer)) s = NameOf(outer) + "." + s;
  return s;
}

int FindName(const char* text) {
  static std::mutex m;
  static std::unordered_map<std::string, int> cache;
  std::lock_guard lock(m);
  if (auto it = cache.find(text); it != cache.end()) return it->second;
  int found = -1;
  for (int i = 0, n = NameCount(); i < n; ++i)
    if (NameText(i) == text) { found = i; break; }
  if (found >= 0 || NameCount() > 0) cache[text] = found;
  return found;
}

namespace {

// "Foo_3" is kept as the name "Foo" with number 4, and "Foo" as number 0. Some names end in a
// number that is part of the text, so both readings are tried.
struct NameMatch {
  int whole = -1, base = -1, number = 0;
  bool Matches(Obj o) const {
    int idx = Mem::Get<int32_t>(o + Off::Name, -1), num = Mem::Get<int32_t>(o + Off::Name + 4, 0);
    return (idx == whole && num == 0) || (base >= 0 && idx == base && num == number);
  }
};

NameMatch MatchFor(const char* name) {
  NameMatch m;
  m.whole = FindName(name);
  std::string s = name;
  size_t us = s.rfind('_');
  if (us != std::string::npos && us + 1 < s.size() && s.find_first_not_of("0123456789", us + 1) == std::string::npos &&
      (s[us + 1] != '0' || us + 2 == s.size())) {
    m.base = FindName(s.substr(0, us).c_str());
    m.number = std::stoi(s.substr(us + 1)) + 1;
  }
  return m;
}

}  // namespace

Obj Find(const char* name, const char* className, const char* outerName) {
  struct Entry {
    Obj obj = 0;
    ULONGLONG when = 0;
  };
  static std::mutex m;
  static std::unordered_map<std::string, Entry> cache;
  std::string key = std::string(name) + '|' + (className ? className : "") + '|' + (outerName ? outerName : "");
  NameMatch match = MatchFor(name);
  ULONGLONG now = GetTickCount64();
  {
    std::lock_guard lock(m);
    auto it = cache.find(key);
    if (it != cache.end()) {
      Obj o = it->second.obj;
      // Still the same object in the same slot: the answer holds.
      if (o && ObjectAt(Mem::Get<int32_t>(o + Off::Index, -1)) == o && match.Matches(o)) return o;
      if (!o && now - it->second.when < 2000) return 0;
    }
  }
  if (match.whole < 0 && match.base < 0) {
    std::lock_guard lock(m);
    cache[key] = {0, now};
    return 0;
  }
  Obj found = 0;
  for (int i = 0, n = ObjectCount(); i < n && !found; ++i) {
    Obj o = ObjectAt(i);
    if (!o || !match.Matches(o)) continue;
    if (className && NameOf(ClassOf(o)) != className) continue;
    if (outerName && NameOf(OuterOf(o)) != outerName) continue;
    found = o;
  }
  std::lock_guard lock(m);
  cache[key] = {found, now};
  return found;
}

}  // namespace UE3
