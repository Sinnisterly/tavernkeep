#include "ue3/Call.h"

#include <cstring>
#include <map>
#include <mutex>

#include "core/Log.h"
#include "ue3/Layout.h"
#include "ue3/Mem.h"

namespace UE3 {
namespace {

constexpr uint64_t CPF_Parm = 0x80;

Obj FirstChild(Obj s) { return Mem::Get<uintptr_t>(s + Layout::Get().children); }
Obj NextField(Obj f) { return Mem::Get<uintptr_t>(f + Layout::Get().fieldNext); }
Obj SuperOf(Obj s) { return Mem::Get<uintptr_t>(s + Layout::Get().superField); }

}  // namespace

Obj FindFunction(Obj cls, const char* name) {
  for (int depth = 0; cls && depth < 32; cls = SuperOf(cls), ++depth)
    for (Obj f = FirstChild(cls); f; f = NextField(f))
      if (NameOf(f) == name && NameOf(ClassOf(f)) == "Function") return f;
  return 0;
}

Args::Args(Obj func) : func_(func) {
  int size = func ? Mem::Get<int32_t>(func + Layout::Get().propertySize) : 0;
  buf_.assign(size > 0 && size < 0x10000 ? size : 0, 0);
}

Args::Slot Args::Find(const char* name, int wantSize) {
  const auto& L = Layout::Get();
  for (Obj p = func_ ? FirstChild(func_) : 0; p; p = NextField(p)) {
    if (NameOf(p) != name) continue;
    Slot s{Mem::Get<int32_t>(p + L.offset), Mem::Get<int32_t>(p + L.elementSize), p};
    bool isParam = Mem::Get<uint64_t>(p + L.propertyFlags) & CPF_Parm;
    if (!isParam || s.offset < 0 || s.offset + s.size > (int)buf_.size() || (wantSize && s.size != wantSize)) {
      Log::Warn("Call: %s.%s is not a %d byte parameter", NameOf(func_).c_str(), name, wantSize);
      return {};
    }
    return s;
  }
  Log::Warn("Call: %s has no parameter named %s", NameOf(func_).c_str(), name);
  return {};
}

bool Args::Int(const char* name, int v) {
  Slot s = Find(name, 4);
  if (s.offset < 0) return false;
  std::memcpy(&buf_[s.offset], &v, 4);
  return true;
}

bool Args::Float(const char* name, float v) {
  Slot s = Find(name, 4);
  if (s.offset < 0) return false;
  std::memcpy(&buf_[s.offset], &v, 4);
  return true;
}

bool Args::Object(const char* name, Obj v) {
  Slot s = Find(name, 4);
  if (s.offset < 0) return false;
  uint32_t raw = (uint32_t)v;
  std::memcpy(&buf_[s.offset], &raw, 4);
  return true;
}

bool Args::Bool(const char* name, bool v) {
  Slot s = Find(name, 4);
  if (s.offset < 0) return false;
  uint32_t mask = Mem::Get<uint32_t>(s.prop + Layout::Get().boolMask);
  uint32_t word;
  std::memcpy(&word, &buf_[s.offset], 4);
  word = v ? (word | mask) : (word & ~mask);
  std::memcpy(&buf_[s.offset], &word, 4);
  return true;
}

bool Args::Raw(const char* name, const void* data, int size) {
  Slot s = Find(name, size);
  if (s.offset < 0) return false;
  std::memcpy(&buf_[s.offset], data, size);
  return true;
}

bool Args::GetRaw(const char* name, void* out, int size) {
  Slot s = Find(name, size);
  if (s.offset < 0) return false;
  std::memcpy(out, &buf_[s.offset], size);
  return true;
}

int Args::GetInt(const char* name, int fallback) {
  int v = fallback;
  GetRaw(name, &v, 4);
  return v;
}

float Args::GetFloat(const char* name, float fallback) {
  float v = fallback;
  GetRaw(name, &v, 4);
  return v;
}

Obj Args::GetObj(const char* name) {
  uint32_t v = 0;
  GetRaw(name, &v, 4);
  return v;
}

bool Args::GetBool(const char* name) {
  Slot s = Find(name, 4);
  if (s.offset < 0) return false;
  uint32_t word;
  std::memcpy(&word, &buf_[s.offset], 4);
  return (word & Mem::Get<uint32_t>(s.prop + Layout::Get().boolMask)) != 0;
}

// FString is { wchar_t* data; int count including the 0; int capacity }.
bool Args::Str(const char* name, const std::wstring& v) {
  Slot s = Find(name, 12);
  if (s.offset < 0) return false;
  strings_.push_back(v);
  const std::wstring& kept = strings_.back();
  struct { const wchar_t* data; int32_t num, max; } str{kept.c_str(), (int32_t)kept.size() + 1, (int32_t)kept.size() + 1};
  std::memcpy(&buf_[s.offset], &str, sizeof str);
  return true;
}

std::wstring Args::GetStr(const char* name) {
  Slot s = Find(name, 12);
  if (s.offset < 0) return {};
  struct { uintptr_t data; int32_t num, max; } str;
  std::memcpy(&str, &buf_[s.offset], sizeof str);
  if (!str.data || str.num <= 0 || str.num > 4096) return {};
  std::wstring out(str.num - 1, L'\0');
  if (!Mem::Read(str.data, out.data(), (str.num - 1) * sizeof(wchar_t))) return {};
  return out;
}

// FName is { int index; int number }.
bool Args::Name(const char* name, const char* v) {
  Slot s = Find(name, 8);
  if (s.offset < 0) return false;
  int index = FindName(v);
  if (index < 0) {
    Log::Warn("Call: the name %s is not in the name table", v);
    return false;
  }
  int32_t fname[2] = {index, 0};
  std::memcpy(&buf_[s.offset], fname, 8);
  return true;
}

bool Call(Obj obj, const char* funcName, const std::function<void(Args&)>& fill, const std::function<void(Args&)>& read) {
  int slot = Layout::Get().processEventSlot;
  if (!obj || slot < 0) {
    Log::Warn("Call %s: no object, or ProcessEvent not found yet", funcName);
    return false;
  }
  Obj func = FindFunction(ClassOf(obj), funcName);
  if (!func) {
    Log::Warn("Call: %s has no function %s", NameOf(ClassOf(obj)).c_str(), funcName);
    return false;
  }
  Args args(func);
  if (fill) fill(args);
  using ProcessEventFn = void(__thiscall*)(uintptr_t self, uintptr_t func, void* params, void* result);
  auto pe = reinterpret_cast<ProcessEventFn>(Mem::Get<uintptr_t>(Mem::Get<uintptr_t>(obj) + slot * 4));
  if (!pe) return false;
  pe(obj, func, args.Data(), nullptr);
  // A returned string was allocated by the game. It's left with the game, a few bytes per call.
  if (read) read(args);
  return true;
}

}  // namespace UE3
