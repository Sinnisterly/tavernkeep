// Combat tab: damage, enemies, and the enemy list the ESP and labels share.
#include <algorithm>
#include <cmath>
#include <map>
#include <string>

#include "core/Log.h"
#include "features/Feature.h"
#include "features/Scene.h"
#include "features/Util.h"
#include "ue3/Call.h"
#include "ue3/Mem.h"
#include "ue3/Prop.h"
#include "ue3/ScriptHook.h"
#include "ue3/World.h"

namespace Feat {

// Hostile enemies that are alive, shared with the ESP tab.
std::vector<UE3::Obj> HostileEnemies();
std::vector<UE3::Obj> MadeAllies();

namespace {

using namespace UE3;
using Util::Every;

Prop g_health("Pawn", "Health");
Prop g_healthMax("Pawn", "HealthMax");
Prop g_dilation("Actor", "CustomTimeDilation");
Prop g_enraged("DunDefPawn", "bEnraged");

// ---------- Damage ----------
// Every hit on an enemy goes through its TakeDamage on the host. EventInstigator is the player
// (or the player who owns the tower) that hit it.
// A short record of hits on enemies, to track down hits that do no damage. One line every couple
// of seconds at most: who hit what, for how much, and the enemy's health then and at the last hit,
// so a line that shows the same health twice means the earlier hit did nothing.
void LogHit(Obj enemy, uint8_t* locals, Obj pc) {
  static ULONGLONG last = 0;
  static Obj lastEnemy = 0;
  static int lastHealth = 0;
  if (!Every(last, 2000)) return;
  Obj type = Mem::Get<uint32_t>((uintptr_t)locals + 0x20), causer = Mem::Get<uint32_t>((uintptr_t)locals + 0x40);
  // Why a hit might do nothing: a shield (a Djinn casts one on nearby enemies), or the short
  // spawn shield the game gives every enemy for its first 1.5 seconds.
  static Prop invincible("DunDefEnemy", "bInvincible"), created("Actor", "CreationTime");
  static Prop shieldTime("DunDefEnemy", "InitialInvincibilityTimeOut"), timeSeconds("WorldInfo", "TimeSeconds");
  static Prop worldOf("Actor", "WorldInfo");
  const char* why = "";
  if (invincible.GetBool(enemy)) why = ", shielded";
  else if (Obj w = worldOf.Get<Obj>(enemy); w && timeSeconds.Get<float>(w) - created.Get<float>(enemy) < shieldTime.Get<float>(enemy)) why = ", just spawned";
  int health = g_health.Get<int32_t>(enemy);
  Log::Info("Hit check: %s hit for %d by %s with %s (type %s), health %d%s%s%s", NameOf(enemy).c_str(),
            Mem::Get<int32_t>((uintptr_t)locals), pc ? NameOf(pc).c_str() : "nobody", causer ? NameOf(causer).c_str() : "nothing",
            type ? NameOf(type).c_str() : "none", health, enemy == lastEnemy ? ", last hit it had " : "",
            enemy == lastEnemy ? std::to_string(lastHealth).c_str() : "", why);
  lastEnemy = enemy;
  lastHealth = health;
}

bool OnEnemyTakeDamage(Obj self, Obj, uint8_t* locals, void*, Obj caller) {
  // Enemy types pass the hit on to their parent's TakeDamage. Only change it the first time.
  static int takeDamage = FindName("TakeDamage");
  if (caller && Mem::Get<int32_t>(caller + Off::Name) == takeDamage) return false;
  int32_t* amount = reinterpret_cast<int32_t*>(locals);
  Obj pc = ControllerOf(Mem::Get<uint32_t>((uintptr_t)locals + 4));
  LogHit(self, locals, pc);
  if (!pc || *amount <= 0) return false;
  if (WantsOn("One hit kills", pc)) {
    *amount = 99999999;
  } else if (WantsOn("Damage multiplier", pc)) {
    double v = (double)*amount * WantValue("Damage multiplier", pc);
    *amount = (int32_t)std::min(v, 99999999.0);
  }
  return false;
}

const char* Idle(const Ctx&, Obj, const Want&) { return nullptr; }

// ---------- Kill all ----------
Obj DamageTypeClass() {
  static Obj cls = Find("DamageType", "Class", "Engine");
  return cls;
}

const char* KillAll(const Ctx& c, Obj pc, const Want& w) {
  if (!w.pressed || !c.host) return nullptr;
  int n = 0;
  // Allies we made count toward the wave like any enemy, so they go too or the wave can't end.
  std::vector<Obj> targets = HostileEnemies(), allies = MadeAllies();
  targets.insert(targets.end(), allies.begin(), allies.end());
  for (Obj e : targets) {
    Scene::Vec loc = Util::Location(e), zero;
    Call(e, "TakeDamage", [&](Args& a) {
      a.Int("DamageAmount", 99999999);
      a.Object("EventInstigator", pc);
      a.Raw("HitLocation", &loc, 12);
      a.Raw("Momentum", &zero, 12);
      a.Object("DamageType", DamageTypeClass());
    });
    ++n;
  }
  Log::Info("Kill all enemies: hit %d enemies", n);
  return nullptr;
}

// ---------- Freeze or slow ----------
// Each enemy has its own clock speed. The host slows it and everyone sees the result.
const char* FreezeSlow(const Ctx& c, Obj, const Want& w) {
  static std::map<Obj, bool> changed;
  if (!c.host) return nullptr;
  const float speeds[] = {1.0f, 0.5f, 0.2f, 0.01f};
  int pick = std::clamp((int)(w.value + 0.5f), 0, 3);
  float want = w.on ? speeds[pick] : 1.0f;
  if (want == 1.0f) {
    for (auto& [e, on] : changed)
      if (World::Alive(e)) g_dilation.Set<float>(e, 1.0f);
    changed.clear();
    return nullptr;
  }
  for (Obj e : HostileEnemies()) {
    g_dilation.Set<float>(e, want);
    changed[e] = true;
  }
  return nullptr;
}

// ---------- Enrage ----------
const char* Enrage(const Ctx& c, Obj, const Want& w) {
  static ULONGLONG last = 0;
  if (!w.on || !c.host || !Every(last, 500)) return nullptr;
  int pick = (int)(w.value + 0.5f);  // 0 game decides, 1 never, 2 always
  if (pick == 0) return nullptr;
  for (Obj e : HostileEnemies()) {
    bool enraged = g_enraged.GetBool(e);
    if (pick == 2 && !enraged) Call(e, "SetEnragedWithTimer", [](Args& a) { a.Float("Duration", 100000.0f); });
    if (pick == 1 && enraged) Call(e, "ClearEnrageTimer");
  }
  return nullptr;
}

// ---------- Aim lock ----------
// Picks the enemy closest to the middle of your screen and tells the server to aim at it.
const char* AimLock(const Ctx&, Obj pc, const Want& w) {
  static ULONGLONG last = 0;
  static bool wasOn = false;
  if (!w.on) {
    if (wasOn) Call(pc, "ServerSetAutoAimTarget", [](Args& a) { a.Object("autoAimTarget", 0); });
    wasOn = false;
    return nullptr;
  }
  wasOn = true;
  if (!Every(last, 200)) return nullptr;
  Scene::View v = Util::CameraView(pc);
  const float k = 3.14159265f * 2 / 65536.0f;
  float p = v.pitch * k, y = v.yaw * k;
  Scene::Vec fwd{std::cos(p) * std::cos(y), std::cos(p) * std::sin(y), std::sin(p)};
  Obj best = 0;
  float bestDot = 0.9f;  // about 25 degrees from the middle of the screen
  for (Obj e : HostileEnemies()) {
    Scene::Vec l = Util::Location(e);
    float dx = l.x - v.loc.x, dy = l.y - v.loc.y, dz = l.z - v.loc.z;
    float len = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (len < 1) continue;
    float d = (dx * fwd.x + dy * fwd.y + dz * fwd.z) / len;
    if (d > bestDot) {
      bestDot = d;
      best = e;
    }
  }
  if (best) Call(pc, "ServerSetAutoAimTarget", [&](Args& a) { a.Object("autoAimTarget", best); });
  return nullptr;
}

}  // namespace

std::vector<Obj> HostileEnemies() {
  std::vector<Obj> out;
  for (Obj e : World::All("DunDefEnemy"))
    if (g_health.Get<int32_t>(e) > 0 && !Util::IsFriendly(e)) out.push_back(e);
  return out;
}

void RegisterCombat() {
  Def dmg;
  dmg.name = "Damage multiplier";
  dmg.run = &Idle;
  dmg.min = 1, dmg.max = 100, dmg.step = 0.5f, dmg.def = 2;
  dmg.fmt = "x %.1f";
  dmg.install = [] { ScriptHook::WatchAll("DunDefEnemy", "TakeDamage", &OnEnemyTakeDamage); };
  Add(dmg);

  Add("One hit kills", &Idle);
  Add("Aim lock", &AimLock);
  Add("Kill all enemies", &KillAll);

  Def freeze;
  freeze.name = "Freeze or slow enemies";
  freeze.run = &FreezeSlow;
  freeze.labels = {"Normal", "Slow", "Very slow", "Frozen"};
  freeze.def = 3;
  Add(freeze);

  Def enrage;
  enrage.name = "Enemy enrage";
  enrage.run = &Enrage;
  enrage.labels = {"Game", "Never", "Always"};
  enrage.def = 1;
  Add(enrage);
  // "Enemy labels" is registered by the ESP tab, which builds the enemy list.
}

}  // namespace Feat
