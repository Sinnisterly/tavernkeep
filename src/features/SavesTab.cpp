// Saves tab: copies of your hero save file, and putting one back.
#include <windows.h>

#include <algorithm>
#include <mutex>
#include <string>
#include <vector>

#include "core/Log.h"
#include "features/Feature.h"
#include "features/Panels.h"
#include "features/Util.h"
#include "ue3/Game.h"

namespace Feat {
namespace {

// The hero file and the game's own spare copy, both next to the exe.
const wchar_t* kFiles[] = {L"DunDefHeroes.dun.rdx", L"DunDefHeroes.dun.bak.rdx"};

std::wstring GameFolder() {
  wchar_t path[MAX_PATH] = {};
  GetModuleFileNameW(nullptr, path, MAX_PATH);
  std::wstring p = path;
  return p.substr(0, p.find_last_of(L"\\/"));
}

std::wstring BackupRoot() { return GameFolder() + L"\\Tavernkeep\\Backups"; }

std::vector<std::wstring> ListBackups() {
  std::vector<std::wstring> out;
  WIN32_FIND_DATAW fd;
  HANDLE h = FindFirstFileW((BackupRoot() + L"\\*").c_str(), &fd);
  if (h == INVALID_HANDLE_VALUE) return out;
  do {
    if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && fd.cFileName[0] != L'.') out.push_back(fd.cFileName);
  } while (FindNextFileW(h, &fd));
  FindClose(h);
  std::sort(out.rbegin(), out.rend());  // newest first, the names are dates
  return out;
}

const char* BackUpNow(const Ctx&, UE3::Obj, const Want& w) {
  if (!w.pressed) return nullptr;
  SYSTEMTIME t;
  GetLocalTime(&t);
  wchar_t name[64];
  swprintf(name, 64, L"%04d-%02d-%02d %02d-%02d-%02d", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
  std::wstring dir = BackupRoot() + L"\\" + name;
  CreateDirectoryW((GameFolder() + L"\\Tavernkeep").c_str(), nullptr);
  CreateDirectoryW(BackupRoot().c_str(), nullptr);
  CreateDirectoryW(dir.c_str(), nullptr);
  int copied = 0;
  for (const wchar_t* f : kFiles)
    if (CopyFileW((GameFolder() + L"\\" + f).c_str(), (dir + L"\\" + f).c_str(), FALSE)) ++copied;
  if (!copied) {
    RemoveDirectoryW(dir.c_str());
    return "No hero save found yet";
  }
  Log::Info("Back up now: saved %d files to %s", copied, Util::Narrow(dir).c_str());
  return nullptr;
}

const char* Idle(const Ctx&, UE3::Obj, const Want&) { return nullptr; }

// ---------- Restore panel ----------
std::wstring g_picked;
std::string g_result;

void RestorePanel(float, float, float, float, float s) {
  static std::vector<std::wstring> backups;
  static ULONGLONG last = 0;
  if (GetTickCount64() - last > 2000) {
    last = GetTickCount64();
    backups = ListBackups();
  }
  Panels::Title("Restore a backup");
  Panels::Note("Go back to the main menu first. The game saves your heroes when you leave a map, which would write over the restore. Steam may ask which copy to keep afterwards: pick the one on this PC.");
  if (backups.empty()) {
    Panels::Note("No backups yet. Use Back up now first.");
    return;
  }
  Panels::BeginList("backups", 300);
  for (auto& b : backups) {
    std::string n = Util::Narrow(b);
    if (Panels::Item(n.c_str(), n.c_str(), "Heroes and the game's spare copy", b == g_picked)) g_picked = b;
  }
  Panels::EndList();
  if (g_picked.empty()) return;
  if (Panels::Button("Restore this one", s)) {
    // Keep what's there now too, in case the restore was a mistake.
    Want once;
    once.pressed = true;
    BackUpNow(Ctx{}, 0, once);
    int copied = 0;
    std::wstring dir = BackupRoot() + L"\\" + g_picked;
    for (const wchar_t* f : kFiles)
      if (CopyFileW((dir + L"\\" + f).c_str(), (GameFolder() + L"\\" + f).c_str(), FALSE)) ++copied;
    g_result = copied ? "Restored. Your old save was backed up first." : "Couldn't copy the files back.";
    Log::Info("Restore: %s (%d files)", g_result.c_str(), copied);
  }
  if (!g_result.empty()) Panels::Note(g_result.c_str());
}

}  // namespace

void BackUpSaves() {
  Want once;
  once.pressed = true;
  BackUpNow(Ctx{}, 0, once);
}

void RegisterSaves() {
  Add("Back up now", &BackUpNow);

  Def restore;
  restore.name = "Restore a backup";
  restore.run = &Idle;
  restore.panel = &RestorePanel;
  Add(restore);
}

}  // namespace Feat
