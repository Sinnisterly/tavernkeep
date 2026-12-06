#include "ue3/Dumper.h"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

#include "core/Log.h"
#include "ue3/Core.h"
#include "ue3/Layout.h"
#include "ue3/Mem.h"

namespace UE3::Dumper {
namespace {

struct Field {
  int offset;
  std::string line;
};

std::string Hex(uint32_t v) {
  char b[16];
  snprintf(b, sizeof b, "0x%X", v);
  return b;
}

// Readable names for the function flags that matter for a menu.
std::string FlagWords(uint32_t f) {
  struct { uint32_t bit; const char* word; } bits[] = {
      {0x400, "native"}, {0x40, "net"}, {0x80, "reliable"}, {0x200000, "server"},
      {0x1000000, "client"}, {0x2000, "static"}, {0x800, "event"}, {0x100, "simulated"}, {0x20000, "public"}};
  std::string s;
  for (auto& b : bits)
    if (f & b.bit) s += (s.empty() ? "" : " ") + std::string(b.word);
  return s;
}

void WriteClass(FILE* out, FILE* rpc, Obj cls) {
  const auto& L = Layout::Get();
  Obj super = Mem::Get<uintptr_t>(cls + L.superField);
  int size = Mem::Get<int32_t>(cls + L.propertySize);
  fprintf(out, "class %s : %s  size %s\n", PathOf(cls).c_str(), super ? NameOf(super).c_str() : "-", Hex(size).c_str());

  std::vector<Field> props;
  std::vector<std::string> funcs;
  int guard = 0;
  for (Obj f = Mem::Get<uintptr_t>(cls + L.children); f && guard < 20000; f = Mem::Get<uintptr_t>(f + L.fieldNext), ++guard) {
    std::string kind = NameOf(ClassOf(f));
    if (kind == "Function") {
      uint32_t flags = Mem::Get<uint32_t>(f + L.functionFlags);
      std::string line = "  fn " + NameOf(f) + "  [" + FlagWords(flags) + "] " + Hex(flags) +
                         "  frame " + Hex(Mem::Get<int32_t>(f + L.propertySize));
      // Parameters, return value and locals, in the order the frame lays them out.
      int argGuard = 0;
      for (Obj a = Mem::Get<uintptr_t>(f + L.children); a && argGuard < 200; a = Mem::Get<uintptr_t>(a + L.fieldNext), ++argGuard) {
        uint32_t pf = Mem::Get<uint32_t>(a + L.propertyFlags);
        const char* role = (pf & 0x400) ? "return" : (pf & 0x100) ? "out" : (pf & 0x10) ? "optional" : (pf & 0x80) ? "param" : "local";
        line += "\n      " + Hex(Mem::Get<int32_t>(a + L.offset)) + "  " + role + "  " + NameOf(ClassOf(a)) + " " + NameOf(a) +
                "  size " + std::to_string(Mem::Get<int32_t>(a + L.elementSize));
      }
      funcs.push_back(line);
      if (flags & 0x40) fprintf(rpc, "%s.%s  [%s]\n", NameOf(cls).c_str(), NameOf(f).c_str(), FlagWords(flags).c_str());
    } else if (kind.size() > 8 && kind.compare(kind.size() - 8, 8, "Property") == 0) {
      int off = Mem::Get<int32_t>(f + L.offset);
      int elem = Mem::Get<int32_t>(f + L.elementSize);
      int dim = Mem::Get<int32_t>(f + L.arrayDim);
      std::string line = "  " + Hex(off) + "  " + kind + " " + NameOf(f) + (dim > 1 ? "[" + std::to_string(dim) + "]" : "") +
                         "  size " + std::to_string(elem);
      if (kind == "BoolProperty") line += "  bit " + Hex(Mem::Get<uint32_t>(f + L.boolMask));
      props.push_back({off, line});
    }
  }
  std::stable_sort(props.begin(), props.end(), [](const Field& a, const Field& b) { return a.offset < b.offset; });
  for (auto& p : props) fprintf(out, "%s\n", p.line.c_str());
  for (auto& f : funcs) fprintf(out, "%s\n", f.c_str());
  fprintf(out, "\n");
}

}  // namespace

bool Run(const std::wstring& folder) {
  CreateDirectoryW(folder.c_str(), nullptr);
  FILE* out = _wfopen((folder + L"\\classes.txt").c_str(), L"w");
  FILE* rpc = _wfopen((folder + L"\\rpcs.txt").c_str(), L"w");
  if (!out || !rpc) {
    if (out) fclose(out);
    if (rpc) fclose(rpc);
    Log::Error("Dump: could not write to the dump folder");
    return false;
  }
  int classes = 0, n = ObjectCount();
  for (int i = 0; i < n; ++i) {
    Obj o = ObjectAt(i);
    if (!o || NameOf(ClassOf(o)) != "Class") continue;
    WriteClass(out, rpc, o);
    ++classes;
  }
  fclose(out);
  fclose(rpc);
  Log::Info("Dump: wrote %d classes from %d objects", classes, n);
  return true;
}

}  // namespace UE3::Dumper
