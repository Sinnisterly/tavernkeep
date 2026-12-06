#include "ue3/Game.h"

#include <windows.h>

#include <atomic>
#include <mutex>

#include "ue3/Call.h"
#include "ue3/Core.h"
#include "ue3/GameThread.h"
#include "ue3/Layout.h"
#include "ue3/Mem.h"

namespace UE3::Game {
namespace {

std::atomic<bool> g_ready{false};
std::mutex g_mutex;
ULONGLONG g_lastLookup = 0;
Role g_role = Role::Unknown;
std::string g_map;
int g_netModeOffset = -1;

// The readable map name, asked from the game on its own thread. g_titleFor is the map it belongs to.
std::string g_title;
std::string g_titleFor;
bool g_titleAsked = false;

std::string Utf8(const std::wstring& w) {
  int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
  std::string out(n > 0 ? n : 0, ' ');
  if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), out.data(), n, nullptr, nullptr);
  return out;
}

// The game keeps each map's readable name in its campaign level list, and its replication info
// has a call that returns it. That object is copied to every player, so this works for guests too.
void AskTitle(const std::string& forMap) {
  g_titleAsked = true;
  GameThread::Post([forMap] {
    static const int worldOff = Layout::PropertyOffset(Find("Actor", "Class", "Engine"), "WorldInfo");
    static const int griOff = Layout::PropertyOffset(Find("WorldInfo", "Class", "Engine"), "GRI");
    Obj pc = GameThread::LocalController();
    Obj world = (pc && worldOff >= 0) ? Mem::Get<uintptr_t>(pc + worldOff) : 0;
    Obj gri = (world && griOff >= 0) ? Mem::Get<uintptr_t>(world + griOff) : 0;
    std::wstring title;
    if (gri) Call(gri, "GetLevelFriendlyNameWithoutFormatting", {}, [&](Args& a) { title = a.GetStr("ReturnValue"); });
    std::lock_guard lock(g_mutex);
    if (g_titleFor != forMap) return;  // the map changed while we waited
    if (!gri) { g_titleAsked = false; return; }  // not replicated yet, ask again on the next look
    g_title = Utf8(title);
  });
}

// The live WorldInfo is the newest one that isn't the class default. Old ones linger until garbage collection.
Obj FindWorldInfo() {
  Obj best = 0;
  int n = ObjectCount();
  for (int i = n - 1; i >= 0; --i) {
    Obj o = ObjectAt(i);
    if (!o || NameOf(ClassOf(o)) != "WorldInfo") continue;
    if (NameOf(o).rfind("Default__", 0) == 0) continue;
    best = o;
    break;
  }
  return best;
}

void Refresh() {
  ULONGLONG now = GetTickCount64();
  if (now - g_lastLookup < 2000) return;
  g_lastLookup = now;

  if (g_netModeOffset < 0) g_netModeOffset = Layout::PropertyOffset(Find("WorldInfo", "Class", "Engine"), "NetMode");
  Obj world = FindWorldInfo();
  if (!world || g_netModeOffset < 0) { g_role = Role::Unknown; g_map.clear(); return; }

  // ENetMode: 0 standalone, 1 dedicated server, 2 listen server, 3 client.
  switch (Mem::Get<uint8_t>(world + g_netModeOffset, 0xFF)) {
    case 0: g_role = Role::Solo; break;
    case 1:
    case 2: g_role = Role::Host; break;
    case 3: g_role = Role::Guest; break;
    default: g_role = Role::Unknown; break;
  }
  // WorldInfo lives in TheWorld.PersistentLevel inside the map's package.
  Obj top = world;
  for (int i = 0; i < 8 && OuterOf(top); ++i) top = OuterOf(top);
  g_map = NameOf(top);
  if (g_map != g_titleFor) {
    g_titleFor = g_map;
    g_title.clear();
    g_titleAsked = false;
  }
  if (!g_titleAsked && GameThread::Running()) AskTitle(g_map);
}

}  // namespace

void SetReady() { g_ready = true; }

Role CurrentRole() {
  if (!g_ready) return Role::Unknown;
  std::lock_guard lock(g_mutex);
  Refresh();
  return g_role;
}

std::string MapName() {
  if (!g_ready) return {};
  std::lock_guard lock(g_mutex);
  Refresh();
  return g_title.empty() ? g_map : g_title;
}

}  // namespace UE3::Game
