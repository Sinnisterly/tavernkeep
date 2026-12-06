#pragma once
#include <cstdint>

#include "ue3/Core.h"
#include "ue3/Layout.h"
#include "ue3/Mem.h"

namespace UE3 {

// A property found by class and name the first time it is used, then remembered.
// Declare them static next to the code that uses them: static Prop health("Pawn", "Health");
class Prop {
 public:
  Prop(const char* cls, const char* name) : cls_(cls), name_(name) {}

  bool Ok() { Resolve(); return off_ >= 0; }
  int Offset() { Resolve(); return off_; }

  template <typename T>
  T Get(Obj o, T fallback = T{}) {
    Resolve();
    return (o && off_ >= 0) ? Mem::Get<T>(o + off_, fallback) : fallback;
  }
  template <typename T>
  bool Set(Obj o, const T& v) {
    Resolve();
    return o && off_ >= 0 && Mem::Set<T>(o + off_, v);
  }
  // Bools share 4 bytes with their neighbours, each with its own bit.
  bool GetBool(Obj o) {
    Resolve();
    return o && off_ >= 0 && (Mem::Get<uint32_t>(o + off_) & mask_);
  }
  bool SetBool(Obj o, bool v) {
    Resolve();
    if (!o || off_ < 0 || !mask_) return false;
    uint32_t w = Mem::Get<uint32_t>(o + off_);
    return Mem::Set<uint32_t>(o + off_, v ? (w | mask_) : (w & ~mask_));
  }

 private:
  void Resolve();
  const char* cls_;
  const char* name_;
  int off_ = -1;
  uint32_t mask_ = 0;
  bool tried_ = false;
};

}  // namespace UE3
