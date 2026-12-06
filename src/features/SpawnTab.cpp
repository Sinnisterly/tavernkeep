// Spawning and allies: turn enemies to your side, spawn enemies and towers, and edit waves.
// The server runs every enemy and tower, and a guest has no call that reaches them (the server
// only takes calls on actors the guest owns, and the build call picks the tower from your own
// hero). So all of these run on the host, and a guest's request reaches it through Host helps.
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#include <imgui.h>

#include "core/Log.h"
#include "features/Feature.h"
#include "features/Panels.h"
#include "features/Util.h"
#include "render/Icons.h"
#include "render/Menu.h"
#include "render/Overlay.h"
#include "ue3/Call.h"
#include "ue3/GameThread.h"
#include "ue3/Mem.h"
#include "ue3/Prop.h"
#include "ue3/ScriptHook.h"
#include "ue3/World.h"

namespace Feat {

std::vector<UE3::Obj> HostileEnemies();

namespace {

using namespace UE3;

Prop g_pcTeam("DunDefPlayerController", "TargetingTeam");
Prop g_enemyTeam("DunDefEnemy", "TargetingTeam");
Prop g_ctrlTeam("DunDefEnemyController", "TargetingTeam");
Prop g_isAlly("DunDefEnemy", "IsPlayerAlly");
Prop g_controller("Pawn", "Controller");
Prop g_pawnOf("Controller", "Pawn");
Prop g_rotation("Actor", "Rotation");
Prop g_worldOf("Actor", "WorldInfo");
Prop g_game("WorldInfo", "Game");
Prop g_health("Pawn", "Health");
Prop g_combat("DunDefGameReplicationInfo", "IsInCombatPhase");

std::set<Obj> g_allies;  // enemies we turned, so Kill all can still finish a wave they hold up

// A message under a row or in a panel that stays up for a few seconds.
struct Note {
  std::mutex m;
  std::string text;
  ULONGLONG until = 0;
  void Set(const std::string& t) {
    std::lock_guard lock(m);
    text = t;
    until = GetTickCount64() + 5000;
    Log::Info("%s", t.c_str());
  }
  std::string Get() {
    std::lock_guard lock(m);
    return GetTickCount64() < until ? text : std::string();
  }
};

// ---------- Allies ----------
// The same switches the game sets for the Summoner's minions: the enemy's team and its
// controller's team ("they don't pull from the same value"), and IsPlayerAlly, which also stops
// its drops. Adding it to the targetable list lets other enemies fight it.
void MakeAlly(Obj enemy, Obj pc) {
  int team = g_pcTeam.Get<int32_t>(pc);
  g_enemyTeam.Set<int32_t>(enemy, team);
  if (Obj ctrl = g_controller.Get<Obj>(enemy)) g_ctrlTeam.Set<int32_t>(ctrl, team);
  g_isAlly.SetBool(enemy, true);
  Call(enemy, "OnPostBeginPlay_AddToTargetableList");
  g_allies.insert(enemy);
}

// Where a player is looking from and towards. Our own camera for us. For a guest on the host,
// their hero's eyes and their controller's aim, which the server keeps.
bool ViewOf(Obj pc, Scene::Vec& from, Scene::Vec& fwd) {
  const float k = 3.14159265f * 2 / 65536.0f;
  int pitch, yaw;
  if (pc == GameThread::LocalController()) {
    Scene::View v = Util::CameraView(pc);
    from = v.loc;
    pitch = v.pitch, yaw = v.yaw;
  } else {
    Obj pawn = g_pawnOf.Get<Obj>(pc);
    if (!pawn) return false;
    from = Util::Location(pawn);
    from.z += 60;
    pitch = Mem::Get<int32_t>(pc + g_rotation.Offset());
    yaw = Mem::Get<int32_t>(pc + g_rotation.Offset() + 4);
  }
  float p = pitch * k, y = yaw * k;
  fwd = {std::cos(p) * std::cos(y), std::cos(p) * std::sin(y), std::sin(p)};
  return true;
}

// The hostile enemy closest to the middle of that player's view, within about 25 degrees.
Obj AimedEnemy(Obj pc) {
  Scene::Vec from, fwd;
  if (!ViewOf(pc, from, fwd)) return 0;
  Obj best = 0;
  float bestDot = 0.9f;
  for (Obj e : HostileEnemies()) {
    Scene::Vec l = Util::Location(e);
    float dx = l.x - from.x, dy = l.y - from.y, dz = l.z - from.z;
    float len = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (len < 1) continue;
    float d = (dx * fwd.x + dy * fwd.y + dz * fwd.z) / len;
    if (d > bestDot) bestDot = d, best = e;
  }
  return best;
}

Note g_allyNote;

// Training dummies sit on their own team, so anything on the players' side sees them as a target,
// and allies made between waves walk off to hit them. The dummy answers "how much do you want me"
// for every enemy that looks for a target, so it tells our allies no.
bool OnDummyWanted(Obj self, Obj, uint8_t* locals, void* result, Obj) {
  static Obj dummy = Find("DunDefPracticeDummy", "Class");
  if (!result || g_allies.empty() || !dummy || !World::IsA(self, dummy)) return false;
  Obj ctrl = *reinterpret_cast<Obj*>(locals);
  if (!ctrl || !g_allies.count(g_pawnOf.Get<Obj>(ctrl))) return false;
  *static_cast<float*>(result) = -1.0f;
  return true;
}

const char* AllyAimed(const Ctx& c, Obj pc, const Want& w) {
  static std::string shown;
  if (w.pressed && c.host) {
    Obj e = AimedEnemy(pc);
    if (e) {
      MakeAlly(e, pc);
      g_allyNote.Set("Ally: " + Util::Readable(e) + " fights for you now");
    } else if (pc == c.pc) {
      g_allyNote.Set("Ally: look at an enemy first");
    }
  }
  if (pc != c.pc) return nullptr;
  shown = g_allyNote.Get();
  return shown.empty() ? nullptr : shown.c_str();
}

const char* AllyAll(const Ctx& c, Obj pc, const Want& w) {
  if (!w.pressed || !c.host) return nullptr;
  int n = 0;
  for (Obj e : HostileEnemies()) MakeAlly(e, pc), ++n;
  Log::Info("Ally: turned %d enemies", n);
  return nullptr;
}

// ---------- Template lists for the spawner panels ----------
// Enemy and tower templates the game has loaded, found the same way as item templates: objects
// of the class that live in a package, not in the map. Rebuilt on the game thread while a panel
// is open, at most every 10 seconds, and only when the object count moved.
struct Pick {
  Obj obj = 0;
  std::string name, sub;
  Obj texture = 0;
};

struct TemplateList {
  const char* cls;
  Obj (*icon)(Obj);
  std::mutex m;
  std::vector<Pick> items;
  ULONGLONG last = 0;
  int lastCount = -1;
  std::atomic<bool> queued{false};

  std::vector<Pick> Snapshot() {
    ULONGLONG now = GetTickCount64();
    if (now - last > 10000 && !queued.exchange(true)) {
      last = now;
      GameThread::Post([this] {
        int count = ObjectCount();
        bool empty;
        {
          std::lock_guard lock(m);
          empty = items.empty();
        }
        if (empty || std::abs(count - lastCount) > 500) {
          lastCount = count;
          Refresh();
        }
        queued = false;
      });
    }
    std::lock_guard lock(m);
    return items;
  }

  void Refresh() {
    Obj base = Find(cls, "Class");
    static Obj packageClass = Find("Package", "Class", "Core");
    std::vector<Pick> out;
    std::set<std::string> seen;
    for (int i = 0, n = ObjectCount(); i < n && out.size() < 1000; ++i) {
      Obj o = ObjectAt(i);
      if (!o || !World::IsA(o, base) || ClassOf(OuterOf(o)) != packageClass) continue;
      if (NameOf(o).rfind("Default__", 0) == 0) continue;
      Pick p;
      p.obj = o;
      p.name = Util::Readable(o);
      if (p.name.empty() || !seen.insert(p.name + "|" + NameOf(o)).second) continue;
      p.sub = NameOf(o);
      p.texture = icon ? icon(o) : 0;
      out.push_back(p);
    }
    std::sort(out.begin(), out.end(), [](const Pick& a, const Pick& b) { return a.name < b.name; });
    std::lock_guard lock(m);
    items = std::move(out);
  }
};

Obj EnemyIcon(Obj t) {
  static Prop icons("DunDefEnemy", "MiniMapIconTextures");
  auto list = Util::ObjArray(t, icons.Offset());
  return list.empty() ? 0 : Icons::TextureOf(list[0]);
}

Obj TowerIcon(Obj t) {
  static Prop icon("DunDefTower", "MiniMapIconTexture");
  return Icons::TextureOf(icon.Get<Obj>(t));
}

TemplateList g_enemies{"DunDefEnemy", &EnemyIcon};
TemplateList g_towers{"DunDefTower", &TowerIcon};

// Finds the host's own copy of the template an order names.
Obj FindTemplate(const Order& o, const char* cls) {
  Obj base = Find(cls, "Class");
  for (int i = 0, n = ObjectCount(); i < n; ++i) {
    Obj obj = ObjectAt(i);
    if (obj && OrderMatches(o, obj) && World::IsA(obj, base)) return obj;
  }
  return 0;
}

// A searchable picker list. Returns the picked entry, or nullptr.
const Pick* PickList(const char* id, char* search, int searchSize, const std::vector<Pick>& all, Obj& picked, float heightPx, float s) {
  Panels::TextBox((std::string("##") + id).c_str(), search, searchSize, s);
  std::string needle = search;
  std::transform(needle.begin(), needle.end(), needle.begin(), [](unsigned char ch) { return (char)std::tolower(ch); });
  Panels::BeginList(id, heightPx);
  const Pick* chosen = nullptr;
  for (auto& p : all) {
    std::string low = p.name;
    std::transform(low.begin(), low.end(), low.begin(), [](unsigned char ch) { return (char)std::tolower(ch); });
    if (!needle.empty() && low.find(needle) == std::string::npos) continue;
    char key[32];
    snprintf(key, sizeof key, "%p", (void*)p.obj);
    if (Panels::Item(key, p.name.c_str(), p.sub.c_str(), p.obj == picked, Icons::Get(p.texture))) picked = p.obj;
    if (p.obj == picked) chosen = &p;
  }
  Panels::EndList();
  if (all.empty()) Panels::Note("Looking through what the game has loaded...");
  return chosen;
}

// Where the local player is looking, or a few steps in front of the hero if that's sky.
bool SpotAhead(Obj pc, Scene::Vec& at) {
  if (Util::AimPoint(pc, at)) return true;
  Scene::Vec from, fwd;
  Obj pawn = g_pawnOf.Get<Obj>(pc);
  if (!pawn || !ViewOf(pc, from, fwd)) return false;
  at = Util::Location(pawn);
  at.x += fwd.x * 300, at.y += fwd.y * 300;
  return true;
}

// Next to the hero instead, for when aiming with the menu open is a pain: a few steps out the
// way the hero faces, at its feet.
bool g_nearHero = false;

bool SpotNearHero(Obj pc, Scene::Vec& at) {
  Obj pawn = g_pawnOf.Get<Obj>(pc);
  if (!pawn) return false;
  float yaw = Mem::Get<int32_t>(pawn + g_rotation.Offset() + 4) * 3.14159265f * 2 / 65536.0f;
  at = Util::Location(pawn);
  at.x += std::cos(yaw) * 250, at.y += std::sin(yaw) * 250;
  return true;
}

bool SpawnSpot(Obj pc, bool nearHero, Scene::Vec& at) { return nearHero ? SpotNearHero(pc, at) : SpotAhead(pc, at); }

// The last spawn sent, for the Spawn again key.
struct LastSpawn {
  const char* row = nullptr;
  Obj tmpl = 0;
  float a = 0, b = 0;
  Note* note = nullptr;
  std::string what;
};
std::mutex g_lastMutex;
LastSpawn g_last;

// Sends an order from the panel. Runs on the game thread, since it reads the aim.
void SendSpawnOrder(const char* row, Obj tmpl, float a, float b, Note& note, const std::string& what, bool nearHero) {
  {
    std::lock_guard lock(g_lastMutex);
    g_last = {row, tmpl, a, b, &note, what};
  }
  GameThread::Post([row, tmpl, a, b, &note, what, nearHero] {
    Obj pc = GameThread::LocalController();
    if (!World::Alive(tmpl)) return note.Set("That one isn't loaded any more. Pick it again");
    Order o;
    OrderPick(o, tmpl);
    Scene::Vec at;
    if (!pc || !SpawnSpot(pc, nearHero, at)) return note.Set(nearHero ? "Your hero isn't in the map" : "Look at the ground where it should go");
    o.at[0] = at.x, o.at[1] = at.y, o.at[2] = at.z;
    o.a = a, o.b = b;
    if (!SendOrder(row, o)) return note.Set("Needs the host to run Tavernkeep too");
    note.Set(what);
  });
}

// ---------- Enemy spawner ----------
// Spawns through main.WaveSpawnerCreateEnemy, the call the map's wave spawners use, with no
// spawner. That leaves the enemy out of the wave's kill count, so it never holds up a wave.
std::atomic<bool> g_ourSpawn{false};  // tells the wave editor's swap to leave our spawns alone
char g_enemySearch[64] = {};
Obj g_enemyPick = 0;
int g_enemyAmount = 1;
bool g_enemyAsAlly = false;
Note g_enemyNote;

void EnemySpawnOrder(const Ctx& c, const Order& o) {
  Obj tmpl = FindTemplate(o, "DunDefEnemy");
  Obj game = g_game.Get<Obj>(c.world);
  if (!tmpl || !game) return g_enemyNote.Set("Enemy spawner: the host doesn't have that enemy loaded");
  int amount = std::clamp((int)o.a, 1, 50), made = 0;
  bool ally = o.b != 0;
  g_ourSpawn = true;
  for (int i = 0; i < amount; ++i) {
    // A small ring around the spot so they don't spawn inside each other.
    float ang = i * 2.39996f, r = i ? 70.0f * std::sqrt((float)i) : 0;
    float pos[3] = {o.at[0] + r * std::cos(ang), o.at[1] + r * std::sin(ang), o.at[2] + 60};
    int32_t rot[3] = {0, 0, 0};
    Obj e = 0;
    Call(game, "WaveSpawnerCreateEnemy", [&](Args& a) {
      a.Object("aSpawner", 0);
      a.Object("EnemyTemplate", tmpl);
      a.Raw("SpawnLocation", pos, 12);
      a.Raw("SpawnRotation", rot, 12);
    }, [&](Args& a) { e = a.GetObj("ReturnValue"); });
    if (!e) continue;
    ++made;
    if (ally) MakeAlly(e, o.pc);
  }
  g_ourSpawn = false;
  g_enemyNote.Set("Enemy spawner: made " + std::to_string(made) + " " + Util::Readable(tmpl) + (ally ? " on your side" : ""));
}

void EnemyPanel(float, float, float, float, float s) {
  auto all = g_enemies.Snapshot();
  Panels::Title("Enemy spawner");
  const Pick* chosen = PickList("enemies", g_enemySearch, sizeof g_enemySearch, all, g_enemyPick, 330, s);
  if (!chosen) {
    Panels::Note("Pick an enemy. Only enemies the game has loaded are listed, so the map you're on shows its own.");
    return;
  }
  bool big = ImGui::GetIO().KeyShift;
  char buf[16];
  snprintf(buf, sizeof buf, "%d", g_enemyAmount);
  g_enemyAmount = std::clamp(g_enemyAmount + Panels::Stepper("eamount", "How many", buf) * (big ? 10 : 1), 1, 50);
  Panels::Check("eally", "Spawn on your side", &g_enemyAsAlly);
  Panels::Check("enear", "Next to my hero, not where I look", &g_nearHero);
  if (Panels::Button(g_nearHero ? "Spawn next to me" : "Spawn where I'm looking", s))
    SendSpawnOrder("Enemy spawner", chosen->obj, (float)g_enemyAmount, g_enemyAsAlly ? 1.0f : 0.0f, g_enemyNote,
                   "Spawning " + std::to_string(g_enemyAmount) + " " + chosen->name, g_nearHero);
  std::string note = g_enemyNote.Get();
  Panels::Note(note.empty() ? "Spawned enemies don't count toward the wave. Everyone sees them." : note.c_str());
}

// ---------- Tower spawner ----------
// Spawns the tower the same way the build ability does, Spawn with the template and then
// InitializeForInstigator with your hero. No mana and no unit check, but the units still count.
char g_towerSearch[64] = {};
Obj g_towerPick = 0;
Note g_towerNote;

void TowerSpawnOrder(const Ctx&, const Order& o) {
  Obj tmpl = FindTemplate(o, "DunDefTower");
  Obj pawn = g_pawnOf.Get<Obj>(o.pc);
  if (!tmpl) return g_towerNote.Set("Tower spawner: the host doesn't have that tower loaded");
  if (!pawn) return g_towerNote.Set("Tower spawner: your hero isn't in the map");
  int32_t rot[3] = {0, Mem::Get<int32_t>(pawn + g_rotation.Offset() + 4), 0};
  Obj tower = 0;
  Call(pawn, "Spawn", [&](Args& a) {
    a.Object("SpawnClass", ClassOf(tmpl));
    a.Raw("SpawnLocation", o.at, 12);
    a.Raw("SpawnRotation", rot, 12);
    a.Object("ActorTemplate", tmpl);
    a.Bool("bNoCollisionFail", true);
  }, [&](Args& a) { tower = a.GetObj("ReturnValue"); });
  if (!tower) return g_towerNote.Set("Tower spawner: the game wouldn't place " + Util::Readable(tmpl) + " there");
  Call(tower, "InitializeForInstigator", [&](Args& a) { a.Object("Pawn", pawn); });
  g_towerNote.Set("Tower spawner: built " + Util::Readable(tmpl));
}

void TowerPanel(float, float, float, float, float s) {
  auto all = g_towers.Snapshot();
  Panels::Title("Tower spawner");
  const Pick* chosen = PickList("towers", g_towerSearch, sizeof g_towerSearch, all, g_towerPick, 380, s);
  if (!chosen) {
    Panels::Note("Pick a tower. Towers of heroes you've loaded show up, so the tavern lists the most.");
    return;
  }
  Panels::Check("tnear", "Next to my hero, not where I look", &g_nearHero);
  if (Panels::Button(g_nearHero ? "Build next to me" : "Build where I'm looking", s))
    SendSpawnOrder("Tower spawner", chosen->obj, 1, 0, g_towerNote, "Building " + chosen->name, g_nearHero);
  std::string note = g_towerNote.Get();
  Panels::Note(note.empty() ? "Free, and it skips the unit cap. The tower still uses units. Everyone sees it." : note.c_str());
}

// ---------- Wave editor ----------
// Size: each wave spawner in the map has its own EnemyNumberMultiplier, read when a wave starts.
// We only change it in the build phase, since a change mid-wave would throw off the kill count.
// Swap: every wave spawn goes through main.WaveSpawnerCreateEnemy, so the hook hands it the
// enemy you picked instead. The host keeps whatever the last Apply asked for.
float g_waveSize = 1;
Obj g_swapTo = 0;
std::map<Obj, float> g_origSize;  // spawner -> its own multiplier before we touched it
Note g_waveNote;

bool OnCreateEnemy(Obj, Obj, uint8_t* locals, void*, Obj) {
  if (g_swapTo && !g_ourSpawn) *reinterpret_cast<Obj*>(locals + 0x4) = g_swapTo;
  return false;
}

void WaveEditOrder(const Ctx&, const Order& o) {
  g_waveSize = std::clamp(o.a, 0.5f, 10.0f);
  g_swapTo = o.b != 0 ? FindTemplate(o, "DunDefEnemy") : 0;
  std::string text = "Wave editor: size x" + std::to_string(g_waveSize).substr(0, 4);
  text += g_swapTo ? ", every enemy is now " + Util::Readable(g_swapTo) : (o.b != 0 ? ", the host doesn't have that enemy loaded" : ", no swap");
  g_waveNote.Set(text);
}

const char* WaveEditTick(const Ctx& c, Obj pc, const Want&) {
  static ULONGLONG last = 0;
  static std::vector<Obj> spawners;
  static Obj world = 0;
  static Prop multiplier("DunDef_SeqAct_EnemyWaveSpawner", "EnemyNumberMultiplier");
  if (!c.host || pc != c.pc || !c.gri || g_combat.GetBool(c.gri)) return nullptr;
  if (world != c.world) {  // new map: forget the old spawners
    world = c.world;
    spawners.clear();
    g_origSize.clear();
    last = 0;
  }
  if (g_waveSize == 1 && g_origSize.empty()) return nullptr;
  // Walking every object takes about 30 ms, so the spawners are found once per map. If none
  // turned up yet (the map's still loading), look again every half minute.
  if (spawners.empty() && Util::Every(last, 30000)) {
    static Obj cls = Find("DunDef_SeqAct_EnemyWaveSpawner", "Class");
    spawners.clear();
    for (int i = 0, n = ObjectCount(); i < n; ++i) {
      Obj o = ObjectAt(i);
      if (o && World::IsA(o, cls) && NameOf(o).rfind("Default__", 0) != 0) spawners.push_back(o);
    }
    Log::Info("Wave editor: found %d wave spawners in this map", (int)spawners.size());
  }
  for (Obj sp : spawners) {
    auto it = g_origSize.find(sp);
    if (it == g_origSize.end()) it = g_origSize.emplace(sp, multiplier.Get<float>(sp)).first;
    multiplier.Set<float>(sp, it->second * g_waveSize);
  }
  if (g_waveSize == 1) g_origSize.clear();  // back to normal, nothing left to hold
  return nullptr;
}

char g_waveSearch[64] = {};
Obj g_wavePick = 0;
int g_waveSizeHalves = 2;  // the size in halves, so the arrows step by 0.5
bool g_waveSwap = false;

void WavePanel(float, float, float, float, float s) {
  Panels::Title("Wave editor");
  Panels::Note("Changes the waves still to come. Set it in the build phase, before the wave starts.");
  bool big = ImGui::GetIO().KeyShift;
  char buf[16];
  snprintf(buf, sizeof buf, "x %.1f", g_waveSizeHalves / 2.0f);
  g_waveSizeHalves = std::clamp(g_waveSizeHalves + Panels::Stepper("wsize", "Enemies per wave", buf) * (big ? 10 : 1), 1, 20);
  Panels::Check("wswap", "Swap every enemy for one kind", &g_waveSwap);
  const Pick* chosen = nullptr;
  if (g_waveSwap) {
    auto all = g_enemies.Snapshot();
    chosen = PickList("waveenemies", g_waveSearch, sizeof g_waveSearch, all, g_wavePick, 240, s);
  }
  if (Panels::Button("Apply", s)) {
    if (g_waveSwap && !chosen) {
      g_waveNote.Set("Pick the enemy to swap in first");
    } else {
      Obj tmpl = chosen ? chosen->obj : 0;
      float size = g_waveSizeHalves / 2.0f, swap = chosen ? 1.0f : 0.0f;
      GameThread::Post([tmpl, size, swap] {
        Order o;
        if (tmpl) OrderPick(o, tmpl);
        o.a = size, o.b = swap;
        if (!SendOrder("Wave editor", o)) g_waveNote.Set("Needs the host to run Tavernkeep too");
      });
    }
  }
  if (Panels::Button("Put the waves back to normal", s, false)) {
    g_waveSizeHalves = 2;
    g_waveSwap = false;
    GameThread::Post([] {
      Order o;
      o.a = 1;
      if (!SendOrder("Wave editor", o)) g_waveNote.Set("Needs the host to run Tavernkeep too");
    });
  }
  std::string note = g_waveNote.Get();
  if (!note.empty()) Panels::Note(note.c_str());
}

const char* Idle(const Ctx&, Obj, const Want&) { return nullptr; }

}  // namespace

// Allies we made that are still alive, for Kill all enemies.
std::vector<Obj> MadeAllies() {
  std::vector<Obj> out;
  for (auto it = g_allies.begin(); it != g_allies.end();) {
    if (!World::Alive(*it) || g_health.Get<int32_t>(*it) <= 0) {
      it = g_allies.erase(it);
      continue;
    }
    out.push_back(*it++);
  }
  return out;
}

// The Spawn again key: the last spawn, at your aim this time.
void RepeatLastSpawn() {
  LastSpawn last;
  {
    std::lock_guard lock(g_lastMutex);
    last = g_last;
  }
  if (!last.row) return Log::Info("Spawn again key: nothing spawned yet");
  SendSpawnOrder(last.row, last.tmpl, last.a, last.b, *last.note, last.what, false);
}

void AimMarks(const Ctx& c) {
  // With the menu closed, the ally and spawn notes show in the info box, since the rows can't be seen.
  if (!Overlay::IsBlockingInput()) {
    for (Note* n : {&g_allyNote, &g_enemyNote, &g_towerNote}) {
      std::string t = n->Get();
      if (!t.empty()) Scene::Info(t);
    }
    return;
  }
  const char* panel = OpenPanel();
  std::string open = panel ? panel : "";
  if (open == "Enemy spawner" || open == "Tower spawner") {
    Scene::Vec at;
    if (SpawnSpot(c.pc, g_nearHero, at)) {
      Scene::Mark ring;
      ring.kind = Scene::Kind::Ring;
      ring.pos = at;
      ring.radius = 80;
      ring.col = IM_COL32(255, 214, 120, 220);
      Scene::Add(ring);
      Scene::Mark text;
      text.kind = Scene::Kind::Text;
      text.pos = {at.x, at.y, at.z + 90};
      text.label = open == "Enemy spawner" ? "Spawns here" : "Builds here";
      text.col = IM_COL32(255, 243, 184, 255);
      Scene::Add(text);
    }
  }
  const char* tab = Menu::ShownTab();
  if (tab && std::string(tab) == "Combat" && !panel) {
    if (Obj e = AimedEnemy(c.pc)) {
      static Prop height("Pawn", "EyeHeight");
      Scene::Mark text;
      text.kind = Scene::Kind::Text;
      text.pos = Util::Location(e);
      text.pos.z += std::max(height.Get<float>(e), 40.0f) + 70;
      text.label = "Aimed: " + Util::Readable(e);
      text.col = IM_COL32(150, 255, 150, 255);
      Scene::Add(text);
    }
  }
}

void RegisterSpawn() {
  Def aimed;
  aimed.name = "Make the enemy you aim at an ally";
  aimed.run = &AllyAimed;
  aimed.install = [] { ScriptHook::Watch("DunDefDamageableTarget", "GetEnemyTargetingDesirability", &OnDummyWanted); };
  Add(aimed);
  Add("Make every enemy an ally", &AllyAll);

  Def enemy;
  enemy.name = "Enemy spawner";
  enemy.run = &Idle;
  enemy.panel = &EnemyPanel;
  enemy.order = &EnemySpawnOrder;
  Add(enemy);

  Def tower;
  tower.name = "Tower spawner";
  tower.run = &Idle;
  tower.panel = &TowerPanel;
  tower.order = &TowerSpawnOrder;
  Add(tower);

  Def wave;
  wave.name = "Wave editor";
  wave.run = &WaveEditTick;
  wave.panel = &WavePanel;
  wave.order = &WaveEditOrder;
  wave.install = [] { ScriptHook::WatchAll("main", "WaveSpawnerCreateEnemy", &OnCreateEnemy); };
  Add(wave);
}

}  // namespace Feat
