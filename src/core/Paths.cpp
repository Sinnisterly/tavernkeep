#include "core/Paths.h"

#include <windows.h>
#include <shlobj.h>

#include "Brand.h"

namespace {

bool CanWriteTo(const std::wstring& dir) {
  std::wstring probe = dir + L"\\.tavernkeep-write-test";
  HANDLE h = CreateFileW(probe.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
  if (h == INVALID_HANDLE_VALUE) return false;
  CloseHandle(h);
  return true;
}

}  // namespace

namespace Paths {

const std::wstring& GameDir() {
  static const std::wstring dir = [] {
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring s = path;
    return s.substr(0, s.find_last_of(L"\\/"));
  }();
  return dir;
}

const std::wstring& DataDir() {
  static const std::wstring dir = [] {
    if (CanWriteTo(GameDir())) return GameDir();
    PWSTR local = nullptr;
    std::wstring fallback;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local))) {
      fallback = std::wstring(local) + L"\\" + Brand::Name;
      CoTaskMemFree(local);
      CreateDirectoryW(fallback.c_str(), nullptr);
    }
    return fallback.empty() ? GameDir() : fallback;
  }();
  return dir;
}

}  // namespace Paths
