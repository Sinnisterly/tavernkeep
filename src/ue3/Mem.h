#pragma once
#include <cstdint>

// Small helpers for reading game memory without crashing if a pointer is bad.
namespace Mem {

// Copies size bytes from addr into out. Returns false if any of it can't be read.
bool Read(uintptr_t addr, void* out, size_t size);

template <typename T>
bool Read(uintptr_t addr, T& out) {
  return Read(addr, &out, sizeof(T));
}

// Copies size bytes from in to addr. Returns false if the memory can't be written.
bool Write(uintptr_t addr, const void* in, size_t size);

template <typename T>
bool Set(uintptr_t addr, const T& v) {
  return Write(addr, &v, sizeof(T));
}

template <typename T>
T Get(uintptr_t addr, T fallback = T{}) {
  T v;
  return Read(addr, v) ? v : fallback;
}

// The game exe's address range, used to check that vtables point into it.
struct Range {
  uintptr_t begin = 0, end = 0;
  bool Has(uintptr_t a) const { return a >= begin && a < end; }
};
Range ExeImage();

}  // namespace Mem
