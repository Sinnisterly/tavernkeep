#include "ue3/Mem.h"

#include <windows.h>

#include <cstring>

namespace Mem {

// Kept in its own function: __try can't share a function with objects that need unwinding.
bool Read(uintptr_t addr, void* out, size_t size) {
  if (addr < 0x10000) return false;
  __try {
    std::memcpy(out, reinterpret_cast<const void*>(addr), size);
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

bool Write(uintptr_t addr, const void* in, size_t size) {
  if (addr < 0x10000) return false;
  __try {
    std::memcpy(reinterpret_cast<void*>(addr), in, size);
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

Range ExeImage() {
  auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
  auto dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
  auto nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
  return {base, base + nt->OptionalHeader.SizeOfImage};
}

}  // namespace Mem
