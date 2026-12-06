#include "features/Feature.h"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>

#include "core/Config.h"
#include "core/Log.h"
#include "features/Scene.h"
#include "features/Util.h"
#include "render/Features.h"
#include "ue3/Call.h"
#include "ue3/GameThread.h"
#include "ue3/Prop.h"
#include "ue3/ScriptHook.h"
#include "ue3/World.h"

namespace Feat {
namespace {

// Notes in the log when a row takes long enough in one tick to show up as a stutter.
struct SlowCheck {
  const char* name;
  LARGE_INTEGER start;
  explicit SlowCheck(const char* n) : name(n) { QueryPerformanceCounter(&start); }
  ~SlowCheck() {
    static LARGE_INTEGER freq = [] { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return f; }();
    static std::map<std::string, ULONGLONG> lastLogged;
    LARGE_INTEGER end;
    QueryPerformanceCounter(&end);
    double ms = (end.QuadPart - start.QuadPart) * 1000.0 / freq.QuadPart;
    if (ms < 4.0) return;
    ULONGLONG& last = lastLogged[name];
    if (GetTickCount64() - last < 10000) return;
    last = GetTickCount64();
    Log::Warn("Slow: %s took %.1f ms in one tick", name, ms);
  }
};


std::deque<Def> g_defs;
std::deque<Live> g_lives;
std::map<std::string, int> g_index;
std::map<std::string, Skin::Badge> g_planned;
std::atomic<bool> g_host{false};

// ---------- Host helps link ----------
// A guest asks with the game's own ServerExecRPC, called on their own controller so the host's
// engine accepts it. CommandName is set to "ServerExecRPC", a name every copy of the game has and
// never uses as a command, so the host's Tavernkeep can tell our requests apart. A host without
// Tavernkeep runs the normal body, which finds no handler and does nothing.
// floatParam1 = value, floatParam2 = on, intParam1 = row id, intParam2 = pressed. Row id 0 is hello.
std::atomic<bool> g_hostHasMenu{false};
int g_marker = -1;
std::mutex g_requestsMutex;
std::map<Obj, std::map<int, Want>> g_requests;  // host side: guest controller -> row id -> request

// Orders waiting for the next tick: our own, and on the host the ones guests sent.
// An order is marked by intParam2 = 2, with the names in nameParam1 and 2 and the spot in vecParam1.
struct Pending {
  int row = -1;  // index into g_defs
  Order o;
  bool fromGuest = false;
};
std::mutex g_ordersMutex;
std::vector<Pending> g_orders;

int RowId(const char* name) {
  // A stable small number for a row name, the same on every copy of Tavernkeep.
  uint32_t h = 2166136261u;
  for (const char* p = name; *p; ++p) h = (h ^ (uint8_t)*p) * 16777619u;
  return (int)(h % 60000) + 1;
}

void SendRequest(Obj pc, int id, const Want& w) {
  UE3::Call(pc, "ServerExecRPC", [&](UE3::Args& a) {
    a.Object("twoWayRPCInterfaceActor", pc);
    a.Name("CommandName", "ServerExecRPC");
    a.Float("floatParam1", w.value);
    a.Float("floatParam2", w.on ? 1.0f : 0.0f);
    a.Float("intParam1", (float)id);
    a.Float("intParam2", w.pressed ? 1.0f : 0.0f);
  });
}

// Runs on the host for every ServerExecRPC a player sends.
bool OnServerExecRPC(Obj self, Obj, uint8_t* locals, void*, Obj) {
  if (*reinterpret_cast<int32_t*>(locals + 0x4) != g_marker) return false;
  float value = *reinterpret_cast<float*>(locals + 0x1C);
  bool on = *reinterpret_cast<float*>(locals + 0x20) != 0;
  int id = (int)*reinterpret_cast<float*>(locals + 0x24);
  bool pressed = *reinterpret_cast<float*>(locals + 0x28) != 0;
  if (*reinterpret_cast<float*>(locals + 0x28) == 2.0f) {
    Pending p;
    for (size_t i = 0; i < g_defs.size(); ++i)
      if (RowId(g_defs[i].name) == id) p.row = (int)i;
    if (p.row < 0 || !g_defs[p.row].order) return true;
    p.fromGuest = true;
    p.o.pc = self;
    std::memcpy(p.o.name, locals + 0xC, 8);
    std::memcpy(p.o.outer, locals + 0x14, 8);
    p.o.a = value;
    p.o.b = *reinterpret_cast<float*>(locals + 0x20);
    std::memcpy(p.o.at, locals + 0x2C, 12);
    std::lock_guard lock(g_ordersMutex);
    if (g_orders.size() < 200) g_orders.push_back(p);
    return true;
  }
  if (id == 0) {
    // Hello: tell the guest we run Tavernkeep, with the same call coming back.
    UE3::Call(self, "ClientExecRPC", [&](UE3::Args& a) {
      a.Object("twoWayRPCInterfaceActor", self);
      a.Name("CommandName", "ServerExecRPC");
    });
    return true;
  }
  std::lock_guard lock(g_requestsMutex);
  Want& w = g_requests[self][id];
  w.on = on;
  w.value = value;
  w.pressed = w.pressed || pressed;
  return true;
}

// Runs on the guest when the host answers our hello.
bool OnClientExecRPC(Obj, Obj, uint8_t* locals, void*, Obj) {
  if (*reinterpret_cast<int32_t*>(locals + 0x4) != g_marker) return false;
  if (!g_hostHasMenu.exchange(true)) Log::Info("The host runs Tavernkeep too, so Host helps rows work");
  return true;
}

// ---------- Tick ----------
struct GuestState {
  Want last;
  ULONGLONG lastSent = 0;
};
std::map<int, GuestState> g_sent;
ULONGLONG g_lastHello = 0;
Obj g_lastPc = 0;

// ---------- Remembered settings ----------
// With "Remember my settings" on, the on/off state and value of every switch and slider row is
// kept in Tavernkeep.ini and put back at the next start. Buttons and click-once sliders are left
// out, since they do something the moment they're used.
std::vector<int> g_remembered;  // indexes into g_defs

std::wstring WideName(const char* name) { return std::wstring(name, name + std::strlen(name)); }

std::string RowsSnapshot() {
  std::string out;
  char buf[64];
  for (int i : g_remembered) {
    std::snprintf(buf, sizeof buf, "%d %.3f;", g_lives[i].on.load() ? 1 : 0, g_lives[i].value.load());
    out += buf;
  }
  return out;
}

void SaveRowsIfChanged() {
  static std::string saved;
  static ULONGLONG last = 0;
  if (!Util::Every(last, 1000)) return;
  if (!Config::Get().rememberRows) {
    saved.clear();
    return;
  }
  std::string now = RowsSnapshot();
  if (now == saved) return;
  saved = now;
  Config::ClearSection(L"Rows");
  char buf[64];
  for (int i : g_remembered) {
    bool on = g_lives[i].on.load();
    float v = g_lives[i].value.load();
    if (!on && v == g_defs[i].def) continue;  // only what differs from a fresh start
    std::snprintf(buf, sizeof buf, "%d %.3f", on ? 1 : 0, v);
    Config::WriteText(L"Rows", WideName(g_defs[i].name), buf);
  }
}

void LoadRows() {
  for (auto& tab : Features::All())
    for (auto& sec : tab.sections)
      for (auto& row : sec.rows) {
        auto it = g_index.find(row.name);
        if (it == g_index.end() || g_defs[it->second].oneShot) continue;
        if (row.kind == Features::Kind::Toggle || row.kind == Features::Kind::Slider) g_remembered.push_back(it->second);
      }
  if (!Config::Get().rememberRows) return;
  int n = 0;
  for (int i : g_remembered) {
    std::string text = Config::ReadText(L"Rows", WideName(g_defs[i].name));
    int on = 0;
    float v = 0;
    if (text.empty() || std::sscanf(text.c_str(), "%d %f", &on, &v) != 2) continue;
    const Def& d = g_defs[i];
    float hi = d.labels.empty() ? d.max : (float)d.labels.size() - 1;
    g_lives[i].value = (d.min < hi) ? std::clamp(v, d.min, hi) : v;
    g_lives[i].on = on != 0;
    ++n;
  }
  Log::Info("Remembered settings: %d rows put back", n);
}

// Runs waiting orders as host, or sends ours to the host as a guest.
void RunOrders(const Ctx& c) {
  std::vector<Pending> work;
  {
    std::lock_guard lock(g_ordersMutex);
    work.swap(g_orders);
  }
  for (Pending& p : work) {
    Def& d = g_defs[p.row];
    if (!d.order) continue;
    if (c.host) {
      Order o = p.o;
      if (!o.pc) o.pc = c.pc;
      Log::Info("Order: %s for %s", d.name, UE3::NameOf(o.pc).c_str());
      d.order(c, o);
    } else if (!p.fromGuest && c.pc) {
      UE3::Call(c.pc, "ServerExecRPC", [&](UE3::Args& a) {
        a.Object("twoWayRPCInterfaceActor", c.pc);
        a.Name("CommandName", "ServerExecRPC");
        a.Raw("nameParam1", p.o.name, 8);
        a.Raw("nameParam2", p.o.outer, 8);
        a.Float("floatParam1", p.o.a);
        a.Float("floatParam2", p.o.b);
        a.Float("intParam1", (float)RowId(d.name));
        a.Float("intParam2", 2.0f);
        a.Raw("vecParam1", p.o.at, 12);
      });
      Log::Info("Order: %s sent to the host", d.name);
    }
  }
}

// Every change to a row goes in the log, so a test log says what was on at the time.
// Rows put back by "Remember my settings" show up here too on the first tick.
std::vector<Want> g_loggedRows;

void LogRowChange(size_t i, const Def& d, const Want& w) {
  if (g_loggedRows.size() <= i) g_loggedRows.resize(g_defs.size());
  Want& was = g_loggedRows[i];
  if (w.pressed && !d.oneShot) Log::Info("Row: %s pressed", d.name);
  bool hasValue = d.max > d.min || !d.labels.empty();
  if (w.on != was.on) {
    if (w.on && d.oneShot) Log::Info("Row: %s used at %g", d.name, w.value);
    else if (w.on && hasValue) Log::Info("Row: %s on at %g", d.name, w.value);
    else Log::Info("Row: %s %s", d.name, w.on ? "on" : "off");
  } else if (w.on && hasValue && w.value != was.value && !d.oneShot) {
    Log::Info("Row: %s changed to %g", d.name, w.value);
  }
  was.on = w.on;
  was.value = w.value;
}

// Host side: what each guest asked for through Host helps.
void LogGuestRow(Obj guestPc, const Def& d, const Want& w) {
  static std::map<std::pair<Obj, std::string>, Want> seen;
  Want& was = seen[{guestPc, d.name}];
  if (w.on == was.on && w.value == was.value && !w.pressed) return;
  Log::Info("Row for guest %s: %s %s at %g", UE3::NameOf(guestPc).c_str(), d.name, w.pressed ? "pressed" : (w.on ? "on" : "off"), w.value);
  was = w;
}


void Tick() {
  SaveRowsIfChanged();
  static UE3::Prop pawnProp("Controller", "Pawn");
  static UE3::Prop worldProp("Actor", "WorldInfo");
  static UE3::Prop griProp("WorldInfo", "GRI");
  Ctx c;
  c.pc = UE3::GameThread::LocalController();
  if (!c.pc) {
    Scene::Begin({});
    Scene::Commit();
    return;
  }
  Scene::Begin(Util::CameraView(c.pc));
  c.pawn = pawnProp.Get<Obj>(c.pc);
  c.world = worldProp.Get<Obj>(c.pc);
  c.gri = griProp.Get<Obj>(c.world);
  c.role = UE3::Game::CurrentRole();
  c.host = c.role == UE3::Game::Role::Solo || c.role == UE3::Game::Role::Host;
  g_host = c.host;
  ULONGLONG now = GetTickCount64();

  // A new map means a new controller. As a guest, say hello again so we learn if the host has the menu.
  if (c.pc != g_lastPc) {
    g_lastPc = c.pc;
    g_hostHasMenu = false;
    g_sent.clear();
    g_lastHello = 0;
  }
  if (!c.host && c.role == UE3::Game::Role::Guest && !g_hostHasMenu && now - g_lastHello > 5000) {
    g_lastHello = now;
    SendRequest(c.pc, 0, {});
  }

  std::map<Obj, std::map<int, Want>> requests;
  if (c.host) {
    std::lock_guard lock(g_requestsMutex);
    for (auto it = g_requests.begin(); it != g_requests.end();)
      it = UE3::World::Alive(it->first) ? std::next(it) : g_requests.erase(it);
    requests = g_requests;
    for (auto& [pc, rows] : g_requests)
      for (auto& [id, w] : rows) w.pressed = false;  // a press runs once
  }

  for (size_t i = 0; i < g_defs.size(); ++i) {
    Def& d = g_defs[i];
    Live& l = g_lives[i];
    Want w{l.on.load(), l.value.load(), l.presses.exchange(0) > 0};
    LogRowChange(i, d, w);
    if (d.oneShot && w.on) {
      // One-shot sliders act once per click, then switch back off.
      w.pressed = true;
      l.on = false;
    }
    if (!d.run) { l.why = "Not built yet"; continue; }
    bool hostHelps = g_planned[d.name] == Skin::Badge::HostHelps || d.askHost;
    if (hostHelps && !c.host) {
      // Guest: the host does it. Send changes right away and repeat every few seconds while on.
      int id = RowId(d.name);
      GuestState& gs = g_sent[id];
      bool changed = w.on != gs.last.on || w.value != gs.last.value || w.pressed;
      if (changed || (w.on && now - gs.lastSent > 5000)) {
        SendRequest(c.pc, id, w);
        gs.last = w;
        gs.lastSent = now;
      }
      if (d.askHost) {
        l.why = d.run(c, c.pc, w);
        continue;
      }
      if (d.localToo) d.run(c, c.pc, w);
      l.why = (g_hostHasMenu || c.role != UE3::Game::Role::Guest) ? nullptr : "Needs the host to run Tavernkeep too";
      continue;
    }
    {
      SlowCheck timer(d.name);
      l.why = d.run(c, c.pc, w);
    }
    if (hostHelps && c.host) {
      int id = RowId(d.name);
      for (auto& [guestPc, rows] : requests) {
        auto it = rows.find(id);
        if (it == rows.end()) continue;
        LogGuestRow(guestPc, d, it->second);
        d.run(c, guestPc, it->second);
      }
    }
  }
  RunOrders(c);
  AimMarks(c);
  Scene::Commit();
}

}  // namespace

void OrderPick(Order& o, Obj tmpl) {
  std::memcpy(o.name, reinterpret_cast<void*>(tmpl + UE3::Off::Name), 8);
  Obj outer = UE3::OuterOf(tmpl);
  if (outer) std::memcpy(o.outer, reinterpret_cast<void*>(outer + UE3::Off::Name), 8);
}

bool OrderMatches(const Order& o, Obj obj) {
  Obj outer = UE3::OuterOf(obj);
  return obj && outer && std::memcmp(o.name, reinterpret_cast<void*>(obj + UE3::Off::Name), 8) == 0 &&
         std::memcmp(o.outer, reinterpret_cast<void*>(outer + UE3::Off::Name), 8) == 0;
}

bool SendOrder(const char* row, const Order& o) {
  auto it = g_index.find(row);
  if (it == g_index.end()) return false;
  if (!g_host && !g_hostHasMenu) return false;
  std::lock_guard lock(g_ordersMutex);
  g_orders.push_back({it->second, o, false});
  return true;
}

void Add(Def d) {
  g_index[d.name] = (int)g_defs.size();
  g_defs.push_back(d);
  g_lives.emplace_back();
  g_lives.back().value = d.def;
}

const Def* FindDef(const char* name) {
  auto it = g_index.find(name);
  return it == g_index.end() ? nullptr : &g_defs[it->second];
}

Live* FindLive(const char* name) {
  auto it = g_index.find(name);
  return it == g_index.end() ? nullptr : &g_lives[it->second];
}

std::string ValueText(const char* name) {
  const Def* d = FindDef(name);
  Live* l = FindLive(name);
  if (!d || !l) return {};
  float v = l->value.load();
  if (!d->labels.empty()) {
    int i = std::clamp((int)(v + 0.5f), 0, (int)d->labels.size() - 1);
    if (d->label) {
      std::string named = d->label(i);
      if (!named.empty()) return named;
    }
    return d->labels[i];
  }
  char buf[64];
  std::snprintf(buf, sizeof buf, d->fmt, v);
  return buf;
}

void Step(const char* name, int dir, bool big) {
  const Def* d = FindDef(name);
  Live* l = FindLive(name);
  if (!d || !l) return;
  float hi = d->labels.empty() ? d->max : (float)d->labels.size() - 1;
  float v = l->value.load() + dir * d->step * (big ? 10.0f : 1.0f);
  l->value = std::clamp(v, d->min, hi);
}

void ResetAll() {
  for (size_t i = 0; i < g_defs.size(); ++i) {
    g_lives[i].on = false;
    g_lives[i].value = g_defs[i].def;
  }
}

Skin::Badge BadgeNow(const char* name, Skin::Badge planned) {
  if (g_host && (planned == Skin::Badge::ServerCall || planned == Skin::Badge::HostHelps)) return Skin::Badge::Host;
  return planned;
}

bool HostHasMenu() { return g_hostHasMenu; }

bool WantsOn(const char* row, Obj pc) {
  if (!pc) return false;
  if (pc == UE3::GameThread::LocalController()) {
    Live* l = FindLive(row);
    return l && l->on.load();
  }
  std::lock_guard lock(g_requestsMutex);
  auto it = g_requests.find(pc);
  if (it == g_requests.end()) return false;
  auto r = it->second.find(RowId(row));
  return r != it->second.end() && r->second.on;
}

float WantValue(const char* row, Obj pc) {
  if (pc == UE3::GameThread::LocalController()) {
    Live* l = FindLive(row);
    return l ? l->value.load() : 0;
  }
  std::lock_guard lock(g_requestsMutex);
  auto it = g_requests.find(pc);
  if (it == g_requests.end()) return 0;
  auto r = it->second.find(RowId(row));
  return r != it->second.end() ? r->second.value : 0;
}

Obj ControllerOf(Obj actor) {
  static Obj controllerClass = UE3::Find("Controller", "Class", "Engine");
  static UE3::Prop controller("Pawn", "Controller");
  if (!actor) return 0;
  if (UE3::World::IsA(actor, controllerClass)) return actor;
  return controller.Get<Obj>(actor);
}

namespace {
std::atomic<const char*> g_openPanel{nullptr};
}
void PressRow(const char* name) {
  if (Live* l = FindLive(name)) ++l->presses;
}

const char* OpenPanel() { return g_openPanel; }
void SetOpenPanel(const char* row) { g_openPanel = row; }

void Start() {
  for (auto& tab : Features::All())
    for (auto& sec : tab.sections)
      for (auto& row : sec.rows) g_planned[row.name] = row.badge;
  RegisterHero();
  RegisterDefense();
  RegisterCombat();
  RegisterWave();
  RegisterLoot();
  RegisterEsp();
  RegisterWorld();
  RegisterSaves();
  RegisterSpawn();
  for (auto& d : g_defs)
    if (!g_planned.count(d.name)) Log::Warn("Feature %s has no menu row", d.name);

  g_marker = UE3::FindName("ServerExecRPC");
  UE3::ScriptHook::Watch("DunDefPlayerController", "ServerExecRPC", &OnServerExecRPC);
  UE3::ScriptHook::Watch("DunDefPlayerController", "ClientExecRPC", &OnClientExecRPC);
  for (auto& d : g_defs)
    if (d.install) d.install();
  LoadRows();
  UE3::GameThread::OnTick(&Tick);
  Log::Info("Features: %d rows hooked up", (int)g_defs.size());
}

}  // namespace Feat
