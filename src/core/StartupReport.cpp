#include "core/StartupReport.h"

#include <windows.h>
#include <psapi.h>

#include <set>
#include <string>
#include <vector>

#include "Brand.h"
#include "core/Log.h"
#include "core/Paths.h"

namespace {

std::set<std::wstring> g_seen;

std::string Narrow(const std::wstring& w) {
  int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, nullptr, 0, nullptr, nullptr);
  std::string s(n > 0 ? n - 1 : 0, '\0');
  if (n > 1) WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, s.data(), n, nullptr, nullptr);
  return s;
}

// Swap the user's name out of paths so logs are safe to share.
std::string Tidy(const std::wstring& path) {
  std::string s = Narrow(path);
  char user[256]{};
  DWORD len = sizeof user;
  if (GetEnvironmentVariableA("USERNAME", user, len) && user[0]) {
    for (size_t at; (at = s.find(user)) != std::string::npos;) s.replace(at, strlen(user), "<user>");
  }
  return s;
}

std::vector<std::wstring> LoadedModules() {
  std::vector<std::wstring> out;
  HMODULE mods[1024];
  DWORD needed = 0;
  if (!EnumProcessModules(GetCurrentProcess(), mods, sizeof mods, &needed)) return out;
  for (DWORD i = 0; i < needed / sizeof(HMODULE) && i < 1024; ++i) {
    wchar_t path[MAX_PATH]{};
    if (GetModuleFileNameW(mods[i], path, MAX_PATH)) out.emplace_back(path);
  }
  return out;
}

std::string FileVersion(const std::wstring& path) {
  DWORD dummy = 0;
  DWORD size = GetFileVersionInfoSizeW(path.c_str(), &dummy);
  if (!size) return "unknown";
  std::vector<BYTE> buf(size);
  if (!GetFileVersionInfoW(path.c_str(), 0, size, buf.data())) return "unknown";
  VS_FIXEDFILEINFO* info = nullptr;
  UINT len = 0;
  if (!VerQueryValueW(buf.data(), L"\\", reinterpret_cast<void**>(&info), &len) || !info) return "unknown";
  char out[64];
  snprintf(out, sizeof out, "%u.%u.%u.%u", HIWORD(info->dwFileVersionMS), LOWORD(info->dwFileVersionMS),
           HIWORD(info->dwFileVersionLS), LOWORD(info->dwFileVersionLS));
  return out;
}

// The exe's link time changes with every game build, so it tells us when redux updates.
std::string LinkTime() {
  auto base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
  auto dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
  auto nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
  char out[32];
  snprintf(out, sizeof out, "0x%08lX", nt->FileHeader.TimeDateStamp);
  return out;
}

// Anything with "vac" or "anticheat" in its name, or loaded from outside the game and Windows folders.
bool LooksNotable(const std::wstring& path) {
  std::wstring low = path;
  for (auto& c : low) c = towlower(c);
  if (low.find(L"vac") != std::wstring::npos || low.find(L"anticheat") != std::wstring::npos) return true;
  std::wstring game = Paths::GameDir();
  for (auto& c : game) c = towlower(c);
  return low.rfind(game, 0) != 0 && low.find(L"\\windows\\") == std::wstring::npos;
}

void ListModules(bool onlyNew) {
  int count = 0, notable = 0;
  for (const auto& m : LoadedModules()) {
    if (onlyNew && g_seen.count(m)) continue;
    g_seen.insert(m);
    ++count;
    bool flag = LooksNotable(m);
    notable += flag;
    Log::Info("  %s %s", flag ? "*" : " ", Tidy(m).c_str());
  }
  Log::Info("%d module(s)%s, %d marked * (outside the game and Windows folders, or named like VAC)", count,
            onlyNew ? " new since start" : "", notable);
}

}  // namespace

namespace StartupReport {

void Write() {
  wchar_t exe[MAX_PATH]{};
  GetModuleFileNameW(nullptr, exe, MAX_PATH);
  Log::Info("%ls %s %ls", Brand::Name, Brand::Version, Brand::Credit);
  Log::Info("Game: %s", Tidy(exe).c_str());
  Log::Info("Exe version %s, link time %s", FileVersion(exe).c_str(), LinkTime().c_str());
  Log::Info("Our files go to: %s", Tidy(Paths::DataDir()).c_str());
  Log::Info("Modules loaded at start:");
  ListModules(false);
}

void WriteLateModules() {
  Log::Info("Modules loaded after start:");
  ListModules(true);
}

}  // namespace StartupReport
