// Defense tab: building, keeping and showing towers.
#include <algorithm>
#include <map>
#include <string>

#include "core/Log.h"
#include "features/Feature.h"
#include "features/Scene.h"
#include "features/Util.h"
#include "ue3/Call.h"
#include "ue3/GameThread.h"
#include "ue3/Mem.h"
#include "ue3/Prop.h"
#include "ue3/ScriptHook.h"
#include "ue3/World.h"

namespace Feat {
namespace {

using namespace UE3;
using Util::Every;

Prop g_towerOwner("DunDefTower", "InstigatorController");
Prop g_towerHealth("DunDefDamageableTarget", "Health");
Prop g_towerMax("DunDefDamageableTarget", "MaxHealth");
Prop g_upgradeLevel("DunDefTower", "UpgradeLevel");
Prop g_placementRange("DunDefPlayerAbility_TowerPlacement", "PlacementRange");

std::vector<Obj> TowersOf(Obj pc) {
  std::vector<Obj> out;
  for (Obj t : World::All("DunDefTower"))
    if (g_towerOwner.Get<Obj>(t) == pc) out.push_back(t);
  return out;
}

// The controller an ability belongs to. Abilities are owned by the hero or the controller.
Obj AbilityPc(Obj ability) {
  static Prop owner("Actor", "Owner"), instigator("Actor", "Instigator");
  Obj pc = ControllerOf(owner.Get<Obj>(ability));
  return pc ? pc : ControllerOf(instigator.Get<Obj>(ability));
}

// ---------- Free building and upgrades ----------
// Watches your mana and your towers. When mana goes down in the same tick a tower appears or
// goes up a level, the cost is handed back with the game's own mana call.
const char* FreeBuilding(const Ctx&, Obj pc, const Want& w) {
  static Prop mana("DunDefPlayerController", "ManaPower");
  static int lastMana = -1, lastSig = -1;
  if (!w.on) {
    lastMana = lastSig = -1;
    return nullptr;
  }
  int sig = 0;
  for (Obj t : TowersOf(pc)) sig += 1 + g_upgradeLevel.Get<int32_t>(t);
  int cur = mana.Get<int32_t>(pc);
  if (lastMana >= 0 && cur < lastMana && sig > lastSig) {
    int refund = lastMana - cur;
    Call(pc, "ServerRequestSpendMana", [&](Args& a) { a.Int("AmountToSpend", -refund); });
    cur = lastMana;
  }
  lastMana = cur;
  lastSig = sig;
  return nullptr;
}

// ---------- Range of the upgrade and move abilities ----------
// The range limit is only checked on your own PC. The server's upgrade call doesn't check it.
void LongReach(Obj pc, const char* abilityClass, bool on, std::map<Obj, float>& saved) {
  Obj ability = Util::AbilityOf(pc, abilityClass);
  if (!ability) return;
  auto it = saved.find(ability);
  if (on) {
    if (it == saved.end()) saved[ability] = g_placementRange.Get<float>(ability);
    g_placementRange.Set<float>(ability, 1000000.0f);
  } else if (it != saved.end()) {
    g_placementRange.Set<float>(ability, it->second);
    saved.erase(it);
  }
}

const char* UpgradeAnywhere(const Ctx&, Obj pc, const Want& w) {
  static std::map<Obj, float> saved;
  LongReach(pc, "DunDefPlayerAbility_UpgradeTower", w.on, saved);
  return nullptr;
}

const char* MoveAnywhere(const Ctx&, Obj pc, const Want& w) {
  static std::map<Obj, float> saved;
  LongReach(pc, "DunDefPlayerAbility_MoveTower", w.on, saved);
  return nullptr;
}

// The placement checks. Your own PC asks these before it tells the server the spot is fine,
// and the host asks them again for Place anywhere.
bool OnMovePlacementCheck(Obj self, Obj, uint8_t*, void* result, Obj) {
  if (!result || !WantsOn("Move your towers anywhere", AbilityPc(self))) return false;
  *static_cast<uint32_t*>(result) = 1;
  return true;
}

bool OnBuildPlacementCheck(Obj self, Obj, uint8_t*, void* result, Obj) {
  if (!result || !WantsOn("Place anywhere", AbilityPc(self))) return false;
  *static_cast<uint32_t*>(result) = 1;
  return true;
}

// Host side: the client sends whether its spot is valid. Mark it valid for players with the row on.
bool OnServerPlacementState(Obj self, Obj func, uint8_t* locals, void*, Obj) {
  static Obj moveClass = Find("DunDefPlayerAbility_MoveTower", "Class");
  Obj pc = AbilityPc(self);
  const char* row = World::IsA(self, moveClass) ? "Move your towers anywhere" : "Place anywhere";
  if (WantsOn(row, pc)) *reinterpret_cast<uint32_t*>(locals) |= 1;
  return false;
}

// ---------- Ignore unit cap ----------
bool OnCanPlaceUnitCost(Obj, Obj, uint8_t* locals, void* result, Obj) {
  Obj pc = Mem::Get<uint32_t>((uintptr_t)locals + 4);
  if (!result || !WantsOn("Ignore unit cap", pc)) return false;
  *static_cast<uint32_t*>(result) = 1;
  return true;
}

bool OnAbilityCanPlaceUnitCost(Obj self, Obj, uint8_t*, void* result, Obj) {
  if (!result || !WantsOn("Ignore unit cap", AbilityPc(self))) return false;
  *static_cast<uint32_t*>(result) = 1;
  return true;
}

// ---------- Towers never break and repair ----------
bool OnTowerTakeDamage(Obj self, Obj, uint8_t*, void*, Obj) {
  return WantsOn("Towers never break", g_towerOwner.Get<Obj>(self));
}

void RepairAll(Obj pc) {
  for (Obj t : TowersOf(pc)) {
    int max = g_towerMax.Get<int32_t>(t);
    if (max > 0 && g_towerHealth.Get<int32_t>(t) < max) g_towerHealth.Set<int32_t>(t, max);
  }
}

const char* NeverBreak(const Ctx& c, Obj pc, const Want& w) {
  static std::map<Obj, ULONGLONG> last;
  if (w.on && c.host && Every(last[pc], 500)) RepairAll(pc);
  return nullptr;
}

const char* Repair(const Ctx& c, Obj pc, const Want& w) {
  if (w.pressed && c.host) RepairAll(pc);
  return nullptr;
}

const char* Idle(const Ctx&, Obj, const Want&) { return nullptr; }

// ---------- Crystals ----------
// The crystal's health lives on the server, and no call a guest can send changes it, so both rows
// need the host. The game's own crystal god switch is a check in SubtractHealth, which is where
// every hit on a crystal ends up, so that's the function we skip.
ULONGLONG g_crystalSafeUntil = 0;  // set while anyone has the row on

bool OnCrystalSubtractHealth(Obj, Obj, uint8_t*, void*, Obj) { return GetTickCount64() < g_crystalSafeUntil; }

const char* CrystalSafe(const Ctx& c, Obj, const Want& w) {
  if (w.on && c.host) g_crystalSafeUntil = GetTickCount64() + 1000;
  return nullptr;
}

// Raises each crystal's max health by the multiplier and keeps the same share of it filled.
// Turning it off puts the game's own max back.
const char* CrystalHealth(const Ctx& c, Obj, const Want& w) {
  static std::map<Obj, int> baseMax;
  static ULONGLONG last = 0;
  if (!c.host || (!w.on && baseMax.empty()) || !Every(last, 500)) return nullptr;
  for (Obj crystal : World::All("DunDefCrystalCore")) {
    int max = g_towerMax.Get<int32_t>(crystal), hp = g_towerHealth.Get<int32_t>(crystal);
    if (max <= 0) continue;
    auto it = baseMax.find(crystal);
    if (it == baseMax.end()) {
      if (!w.on) continue;
      it = baseMax.emplace(crystal, max).first;
    }
    double want = w.on ? (double)it->second * w.value : it->second;
    int newMax = (int)std::min(want, 2000000000.0);
    if (newMax == max) continue;
    g_towerMax.Set<int32_t>(crystal, newMax);
    if (hp > 0) g_towerHealth.Set<int32_t>(crystal, std::max(1, (int)((double)hp * newMax / max)));
    if (!w.on) baseMax.erase(it);
  }
  if (!w.on) baseMax.clear();
  return nullptr;
}

// ---------- Upgrade all towers ----------
// The host upgrades each tower to its top level on the spot, free.
// A guest has no call that does that, so it runs the game's own upgrade one level at a time:
// start the upgrade ability, then send the server the tower to upgrade. The server doesn't check
// the distance, but it does charge the usual mana and takes the usual time for each level.
bool CanUpgrade(Obj tower) {
  bool can = false;
  Call(tower, "CanBeUpgraded", {}, [&](Args& a) { can = a.GetBool("ReturnValue"); });
  return can;
}

Obj NextToUpgrade(Obj pc) {
  Obj best = 0;
  int bestLevel = 0;
  for (Obj t : TowersOf(pc)) {
    if (g_towerHealth.Get<int32_t>(t) <= 0 || !CanUpgrade(t)) continue;
    int lvl = g_upgradeLevel.Get<int32_t>(t);
    if (!best || lvl < bestLevel) best = t, bestLevel = lvl;  // lowest first, so they all rise together
  }
  return best;
}

const char* UpgradeAll(const Ctx& c, Obj pc, const Want& w) {
  static Prop mana("DunDefPlayerController", "ManaPower");
  enum class Step { Off, Start, Send, Wait };
  static Step step = Step::Off;
  static Obj tower = 0;
  static int fromLevel = 0;
  static ULONGLONG since = 0, last = 0;
  static const char* why = nullptr;

  if (c.host) {
    if (!w.pressed) return nullptr;
    int levels = 0;
    for (Obj t : TowersOf(pc))
      for (int i = 0; i < 20 && CanUpgrade(t); ++i, ++levels) Call(t, "DoUpgrade");
    Log::Info("Upgrade all towers: %d levels added", levels);
    return nullptr;
  }

  // Guest. A host running Tavernkeep does it at once through the request the row sends.
  if (w.pressed && !HostHasMenu()) {
    step = Step::Start;
    why = nullptr;
  }
  if (step == Step::Off || !Every(last, 200)) return why;
  ULONGLONG now = GetTickCount64();
  Obj ability = Util::AbilityOf(pc, "DunDefPlayerAbility_UpgradeTower");
  if (!ability) {
    step = Step::Off;
    return why = "Your hero can't upgrade towers";
  }
  switch (step) {
    case Step::Start: {
      tower = NextToUpgrade(pc);
      if (!tower) {
        step = Step::Off;
        Log::Info("Upgrade all towers: every tower is at its top level");
        return nullptr;
      }
      int cost = 0;
      Call(tower, "GetCostToUpgradeTower", {}, [&](Args& a) { cost = a.GetInt("ReturnValue"); });
      if (mana.Get<int32_t>(pc) < cost) {
        step = Step::Off;
        return why = "Not enough mana for the next upgrade";
      }
      fromLevel = g_upgradeLevel.Get<int32_t>(tower);
      Call(ability, "RequestActivation", [](Args& a) { a.Bool("bHeld", false); });
      step = Step::Send;
      since = now;
      break;
    }
    case Step::Send:
      if (now - since < 300) break;
      Call(ability, "ServerRequestUpgradeTower", [&](Args& a) { a.Object("tower", tower); });
      step = Step::Wait;
      since = now;
      break;
    case Step::Wait:
      if (!World::Alive(tower) || g_upgradeLevel.Get<int32_t>(tower) > fromLevel) {
        step = Step::Start;
      } else if (now - since > 30000) {
        step = Step::Off;
        Log::Warn("Upgrade all towers: the host didn't start the upgrade");
        return why = "The host didn't start the upgrade";
      }
      break;
    default:
      break;
  }
  return why;
}

// ---------- Range rings ----------
const char* RangeRings(const Ctx&, Obj, const Want& w) {
  static std::map<Obj, float> ranges;
  static ULONGLONG last = 0;
  if (!w.on) {
    ranges.clear();
    return nullptr;
  }
  auto towers = World::All("DunDefTower");
  if (Every(last, 1000)) {
    ranges.clear();
    for (Obj t : towers) {
      bool uses = false;
      Call(t, "UsesRange", {}, [&](Args& a) { uses = a.GetBool("ReturnValue"); });
      if (!uses) continue;
      Call(t, "GetAttackRange", {}, [&](Args& a) { ranges[t] = a.GetFloat("ReturnValue"); });
    }
  }
  for (Obj t : towers) {
    auto it = ranges.find(t);
    if (it == ranges.end() || it->second <= 0) continue;
    Scene::Mark m;
    m.kind = Scene::Kind::Ring;
    m.pos = Util::Location(t);
    m.radius = it->second;
    m.col = IM_COL32(134, 242, 255, 200);
    Scene::Add(m);
  }
  return nullptr;
}

// ---------- Unit count per player ----------
const char* UnitCount(const Ctx& c, Obj, const Want& w) {
  static Prop pris("GameReplicationInfo", "PRIArray"), name("PlayerReplicationInfo", "PlayerName");
  static ULONGLONG last = 0;
  static std::vector<std::string> lines;
  if (!w.on || !c.gri) return nullptr;
  if (Every(last, 500)) {
    lines.clear();
    for (Obj pri : Util::ObjArray(c.gri, pris.Offset())) {
      int used = 0, max = 0;
      Call(c.gri, "GetCurrentTowerUnits", [&](Args& a) { a.Object("ddPRI", pri); }, [&](Args& a) { used = a.GetInt("ReturnValue"); });
      Call(c.gri, "GetMaxTowerUnits", [&](Args& a) { a.Object("ddPRI", pri); }, [&](Args& a) { max = a.GetInt("ReturnValue"); });
      lines.push_back(Util::Narrow(Util::ReadStr(pri, name.Offset())) + ": " + std::to_string(used) + " / " + std::to_string(max) + " units");
    }
  }
  for (auto& l : lines) Scene::Info(l);
  return nullptr;
}

}  // namespace

void RegisterDefense() {
  Add("Free building and upgrades", &FreeBuilding);
  Add("Upgrade from anywhere", &UpgradeAnywhere);

  Def move;
  move.name = "Move your towers anywhere";
  move.run = &MoveAnywhere;
  move.install = [] {
    ScriptHook::WatchAll("DunDefPlayerAbility_MoveTower", "AllowTowerPlacementPosition", &OnMovePlacementCheck);
    ScriptHook::WatchAll("DunDefPlayerAbility_MoveTower", "ServerReceivePlacementState", &OnServerPlacementState);
  };
  Add(move);

  Def cap;
  cap.name = "Ignore unit cap";
  cap.run = &Idle;
  cap.localToo = true;
  cap.install = [] {
    ScriptHook::WatchAll("DunDefGameReplicationInfo", "CanPlaceTowerUnitCost", &OnCanPlaceUnitCost);
    ScriptHook::WatchAll("DunDefPlayerAbility_BuildTower", "CanPlaceTowerUnitCost", &OnAbilityCanPlaceUnitCost);
  };
  Add(cap);

  Def place;
  place.name = "Place anywhere";
  place.run = &Idle;
  place.localToo = true;
  place.install = [] {
    ScriptHook::WatchAll("DunDefPlayerAbility_BuildTower", "AllowTowerPlacementPosition", &OnBuildPlacementCheck);
    ScriptHook::WatchAll("DunDefPlayerAbility_BuildTower", "ServerReceivePlacementState", &OnServerPlacementState);
  };
  Add(place);

  Def never;
  never.name = "Towers never break";
  never.run = &NeverBreak;
  never.install = [] { ScriptHook::WatchAll("DunDefTower", "TakeDamage", &OnTowerTakeDamage); };
  Add(never);

  Add("Repair all", &Repair);

  Def crystalSafe;
  crystalSafe.name = "Crystals never break";
  crystalSafe.run = &CrystalSafe;
  crystalSafe.install = [] { ScriptHook::WatchAll("DunDefCrystalCore", "SubtractHealth", &OnCrystalSubtractHealth); };
  Add(crystalSafe);

  Def crystalHealth;
  crystalHealth.name = "Crystal health";
  crystalHealth.run = &CrystalHealth;
  crystalHealth.min = 1, crystalHealth.max = 100, crystalHealth.step = 1, crystalHealth.def = 5;
  crystalHealth.fmt = "x %.0f";
  Add(crystalHealth);

  Def upgradeAll;
  upgradeAll.name = "Upgrade all towers";
  upgradeAll.run = &UpgradeAll;
  upgradeAll.askHost = true;
  Add(upgradeAll);
  Add("Range rings", &RangeRings);
  Add("Unit count per player", &UnitCount);
}

}  // namespace Feat
