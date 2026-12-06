// Hero tab: survive, move and level rows.
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <string>

#include <imgui.h>

#include "core/Log.h"
#include "features/Feature.h"
#include "features/Panels.h"
#include "features/Util.h"
#include "render/Overlay.h"
#include "ue3/Call.h"
#include "ue3/Layout.h"
#include "ue3/GameThread.h"
#include "ue3/Mem.h"
#include "ue3/Prop.h"
#include "ue3/ScriptHook.h"
#include "ue3/World.h"

namespace Feat {
namespace {

using namespace UE3;
using Util::Every;

Prop g_pawn("Controller", "Pawn");
Prop g_health("Pawn", "Health");
Prop g_healthMax("Pawn", "HealthMax");

// ---------- Demi-god mode ----------
// Hero damage is only ever applied by the server. On the host the hero's TakeDamage is skipped
// for any player with the row on, so nothing hurts them at all.
// A guest whose host has no Tavernkeep can't stop damage. The host does take a guest's hero
// stats as sent, though, so the guest sends its health stat raised as far as the game allows
// (it zeroes any stat over 11500) and asks for a level-up heal when health runs low. The heal
// costs the same mana a level-up does, which is given straight back.
bool OnHeroTakeDamage(Obj self, Obj, uint8_t*, void*, Obj) {
  return WantsOn("Demi-god mode", ControllerOf(self));
}

void SyncHero(Obj pc, Obj hero);

// The hero's stats as the host should see them, with the health stat at the game's limit.
bool BoostedInfo(Obj hero, uint8_t (&info)[152]) {
  static Obj netInfo = Find("HeroNetInfo", "ScriptStruct");
  static Obj healthProp = netInfo ? Layout::FindProperty(netInfo, "HeroHealthModifier") : 0;
  static Prop base("DunDefHero", "HeroHealthModifier");
  if (!healthProp) return false;
  bool ok = false;
  Call(hero, "GetNetInfo", {}, [&](Args& a) { ok = a.GetRaw("ReturnValue", info, sizeof info); });
  if (!ok) return false;
  int total = 0;
  uint8_t health = 1;  // LU_HEALTH
  Call(hero, "GetStatValue", [&](Args& a) { a.Raw("levelUpValue", &health, 1); }, [&](Args& a) { total = a.GetInt("ReturnValue"); });
  int own = base.Get<int32_t>(hero);
  int fromGear = std::max(0, total - own);
  int want = std::max(own, 11400 - fromGear);  // a little under the limit, so a buff can't tip it over
  int off = Mem::Get<int32_t>(healthProp + Layout::Get().offset);
  if (off < 0 || off + 4 > 152) return false;
  std::memcpy(info + off, &want, 4);
  return true;
}

const char* GodMode(const Ctx& c, Obj pc, const Want& w) {
  static ULONGLONG last = 0, lastSend = 0, lastHeal = 0;
  static Obj boostedPawn = 0;
  Obj pawn = g_pawn.Get<Obj>(pc);
  if (c.host) {
    if (!w.on) return nullptr;
    // Top health back up too, in case something hurt the hero another way.
    if (pawn && Every(last, 250)) {
      int hp = g_health.Get<int32_t>(pawn), max = g_healthMax.Get<int32_t>(pawn);
      if (hp > 0 && hp < max) g_health.Set<int32_t>(pawn, max);
    }
    return nullptr;
  }
  // Guest. When the host runs Tavernkeep it handles this through the request the row sends.
  Obj hero = Util::HeroOf(pc);
  if (!w.on || HostHasMenu()) {
    if (boostedPawn && hero) SyncHero(pc, hero);  // send the real stats back
    boostedPawn = 0;
    return nullptr;
  }
  if (!pawn || !hero) return nullptr;
  ULONGLONG now = GetTickCount64();
  int hp = g_health.Get<int32_t>(pawn), max = g_healthMax.Get<int32_t>(pawn);
  bool heal = hp > 0 && max > 0 && hp < max * 6 / 10 && now - lastHeal > 2000;
  // Send again now and then: the game sends the real stats after a level-up or a gear change.
  if (!heal && pawn == boostedPawn && now - lastSend < 10000) return nullptr;
  uint8_t info[152];
  if (!BoostedInfo(hero, info)) return "The game's hero stats were not found";
  int cost = 0;
  if (heal) Call(hero, "GetManaRequiredForPreviousLevelUp", {}, [&](Args& a) { cost = a.GetInt("ReturnValue"); });
  Call(pc, "ServerApplyUpdatedHeroStats", [&](Args& a) {
    a.Raw("Info", info, sizeof info);
    a.Bool("DidLevelUp", heal);
  });
  if (heal && cost > 0) Call(pc, "ServerRequestSpendMana", [&](Args& a) { a.Int("AmountToSpend", -cost); });
  if (heal) lastHeal = now;
  lastSend = now;
  boostedPawn = pawn;
  return nullptr;
}

// ---------- Infinite mana ----------
// The server's spend call with a negative amount adds mana, up to your max.
const char* InfiniteMana(const Ctx&, Obj pc, const Want& w) {
  static Prop mana("DunDefPlayerController", "ManaPower"), maxMana("DunDefPlayerController", "MaxManaPower");
  static ULONGLONG last = 0;
  if (!w.on || !Every(last, 300)) return nullptr;
  int cur = mana.Get<int32_t>(pc), max = maxMana.Get<int32_t>(pc);
  if (max > 0 && cur < max) Call(pc, "ServerRequestSpendMana", [&](Args& a) { a.Int("AmountToSpend", -(max - cur)); });
  return nullptr;
}

// ---------- No cooldowns ----------
// The game times each cooldown from LastCompletionTime. An ability that is still cooling down
// gets that time moved back to just past its cooldown, so it's ready again. Abilities that are
// ready are left alone, as is everything else about them: writing a far-off time onto every
// ability each tick stopped hero shots from landing at all.
// Runs on your PC for the button, and on the host for the server's own check.
const char* NoCooldowns(const Ctx& c, Obj pc, const Want& w) {
  static Prop completed("DunDefPlayerAbility", "LastCompletionTime"), interval("DunDefPlayerAbility", "ActivationInterval");
  static Prop timeSeconds("WorldInfo", "TimeSeconds");
  if (!w.on || !c.world) return nullptr;
  float now = timeSeconds.Get<float>(c.world);
  for (Obj a : Util::Abilities(pc)) {
    float cd = interval.Get<float>(a), done = completed.Get<float>(a);
    if (cd > 0 && now - done < cd) completed.Set<float>(a, now - cd - 0.1f);
  }
  return nullptr;
}

// ---------- Run speed and jump ----------
// The hero's speed is worked out each tick from several multipliers. ExtraMovementSpeedMultiplier
// is normally 1 and only set by a few items, so we own it while the row is on.
const char* RunSpeed(const Ctx&, Obj pc, const Want& w) {
  static Prop extra("UDKGamePawn", "ExtraMovementSpeedMultiplier");
  static std::map<Obj, bool> changed;
  Obj pawn = g_pawn.Get<Obj>(pc);
  if (!pawn) return nullptr;
  if (w.on) {
    extra.Set<float>(pawn, w.value);
    changed[pawn] = true;
  } else if (changed.erase(pawn)) {
    extra.Set<float>(pawn, 1.0f);
  }
  return nullptr;
}

const char* JumpHeight(const Ctx& c, Obj pc, const Want& w) {
  static Prop jumpZ("Pawn", "JumpZ"), replicated("DunDefPlayer", "ReplicatedJumpZ");
  static std::map<Obj, float> base;  // the hero's own jump before we changed it
  Obj pawn = g_pawn.Get<Obj>(pc);
  if (!pawn) return nullptr;
  auto it = base.find(pawn);
  if (w.on) {
    if (it == base.end()) it = base.emplace(pawn, jumpZ.Get<float>(pawn)).first;
    float z = it->second * w.value;
    jumpZ.Set<float>(pawn, z);
    if (c.host) replicated.Set<float>(pawn, z);
  } else if (it != base.end()) {
    jumpZ.Set<float>(pawn, it->second);
    if (c.host) replicated.Set<float>(pawn, it->second);
    base.erase(it);
  }
  return nullptr;
}

// ---------- Hover ----------
// Every hero has the hover code, but only ones with bAllowHover run it (the Summoner, for one).
// We switch that on for our own hero, then the game floats it for a few seconds after each jump.
// StartHovering on the controller tells the host we want to hover.
const char* Hover(const Ctx&, Obj pc, const Want& w) {
  static Prop allow("DunDefPlayer", "bAllowHover"), wants("DunDefPlayer", "bWantsHovering");
  static bool sent = false;
  static Obj changed = 0;  // the hero we switched hover on for, so off can switch it back
  Obj pawn = g_pawn.Get<Obj>(pc);
  if (w.on && pawn) {
    if (!allow.GetBool(pawn)) {
      allow.SetBool(pawn, true);
      changed = pawn;
    }
    wants.SetBool(pawn, true);
  }
  if (!w.on && changed) {
    if (changed == pawn) {
      wants.SetBool(pawn, false);
      allow.SetBool(pawn, false);
    }
    changed = 0;
  }
  if (w.on != sent && pawn) {
    Call(pc, w.on ? "StartHovering" : "StopHovering");
    sent = w.on;
  }
  return nullptr;
}

// ---------- Fly and No clip ----------
// The game already flies heroes: hover switches the hero to flying physics while it stays in its
// normal walking state, so attacking and building still work. We do the same and keep it there.
// Moving around uses the hero's own movement, and we set the up and down speed ourselves.
// No clip is the engine's ghost cheat on top: no collision with the world or anything in it.
// The server runs every hero's movement, so for a guest the host has to fly their hero too. The
// guest's up or down key goes to the host as the row's value.
constexpr uint8_t kFlying = 4, kFalling = 2;
constexpr float kClimbSpeed = 700;

struct Flyer {
  bool ghost = false;
  bool allowHover = false;  // the Summoner's hover code would drop us out of flying
  float airSpeed = 0;
  bool collide = true, block = true;
};
std::map<Obj, Flyer> g_flyers;  // hero -> how it was before we made it fly

// Space goes up, Ctrl goes down, only while you're playing (menu closed, game in front).
int ClimbKeys() {
  DWORD pid = 0;
  GetWindowThreadProcessId(GetForegroundWindow(), &pid);
  if (Overlay::IsBlockingInput() || pid != GetCurrentProcessId()) return 0;
  int dir = 0;
  if (GetAsyncKeyState(VK_SPACE) & 0x8000) ++dir;
  if (GetAsyncKeyState(VK_CONTROL) & 0x8000) --dir;
  return dir;
}

void StopFlying(Obj pawn, const Flyer& was) {
  static Prop allow("DunDefPlayer", "bAllowHover"), air("Pawn", "AirSpeed");
  if (was.ghost) {
    Call(pawn, "CheatWalk");
    Call(pawn, "SetCollision", [&](Args& a) {
      a.Bool("bNewColActors", was.collide);
      a.Bool("bNewBlockActors", was.block);
    });
  } else {
    uint8_t fall = kFalling;
    Call(pawn, "SetPhysics", [&](Args& a) { a.Raw("newPhysics", &fall, 1); });
  }
  allow.SetBool(pawn, was.allowHover);
  air.Set<float>(pawn, was.airSpeed);
}

const char* FlyTick(const Ctx& c, Obj pc, const Want& w, bool ghost) {
  static Prop allow("DunDefPlayer", "bAllowHover"), air("Pawn", "AirSpeed"), ground("Pawn", "GroundSpeed");
  static Prop physics("Actor", "Physics"), velocity("Actor", "Velocity");
  static Prop collide("Actor", "bCollideActors"), block("Actor", "bBlockActors");
  const char* row = ghost ? "No clip" : "Fly";
  // Fly and No clip share one hero. No clip wins when both are on.
  bool want = w.on && (ghost || !WantsOn("No clip", pc));
  int dir = (int)w.value;
  if (pc == c.pc) {
    dir = ClimbKeys();
    if (Live* l = FindLive(row)) l->value = (float)dir;  // a guest's key goes to the host this way
  }
  for (auto it = g_flyers.begin(); it != g_flyers.end();)  // heroes that died or left
    it = World::Alive(it->first) ? std::next(it) : g_flyers.erase(it);

  Obj pawn = g_pawn.Get<Obj>(pc);
  if (!pawn) return nullptr;
  auto it = g_flyers.find(pawn);
  bool mine = it != g_flyers.end() && it->second.ghost == ghost;
  if (!want) {
    if (mine) {
      StopFlying(pawn, it->second);
      g_flyers.erase(it);
      Log::Info("%s: off for %s", row, NameOf(pc).c_str());
    }
    return nullptr;
  }
  if (it != g_flyers.end() && !mine) {  // switching between Fly and No clip
    StopFlying(pawn, it->second);
    g_flyers.erase(it);
    it = g_flyers.end();
  }
  if (it == g_flyers.end()) {
    Flyer f;
    f.ghost = ghost;
    f.allowHover = allow.GetBool(pawn);
    f.airSpeed = air.Get<float>(pawn);
    f.collide = collide.GetBool(pawn);
    f.block = block.GetBool(pawn);
    g_flyers[pawn] = f;
    Call(pawn, ghost ? "CheatGhost" : "CheatFly");
    Log::Info("%s: on for %s", row, NameOf(pc).c_str());
  }
  allow.SetBool(pawn, false);
  // Flying tops out at AirSpeed, which is slow on most heroes, so match the run speed.
  air.Set<float>(pawn, std::max(ground.Get<float>(pawn), kClimbSpeed));
  if (physics.Get<uint8_t>(pawn) != kFlying) {
    uint8_t fly = kFlying;
    Call(pawn, "SetPhysics", [&](Args& a) { a.Raw("newPhysics", &fly, 1); });
  }
  // The hero's movement never asks to go up or down, so set that speed here. 0 holds the height.
  Mem::Set<float>(pawn + velocity.Offset() + 8, std::clamp(dir, -1, 1) * kClimbSpeed);
  return nullptr;
}

const char* Fly(const Ctx& c, Obj pc, const Want& w) { return FlyTick(c, pc, w, false); }
const char* NoClip(const Ctx& c, Obj pc, const Want& w) { return FlyTick(c, pc, w, true); }

// ---------- Level and stats ----------
std::map<Obj, std::array<int, 10>> g_addedPoints;  // hero -> points we added to each stat

// Sends the hero's level and stats to the host the same way the game does after a level up.
void SyncHero(Obj pc, Obj hero) {
  uint8_t info[152] = {};
  bool ok = false;
  Call(hero, "GetNetInfo", {}, [&](Args& a) { ok = a.GetRaw("ReturnValue", info, sizeof info); });
  if (!ok) return;
  Call(pc, "ServerApplyUpdatedHeroStats", [&](Args& a) {
    a.Raw("Info", info, sizeof info);
    a.Bool("DidLevelUp", false);
  });
}

// Going up: the hero gets the experience for the new level, and the game's own level-up then
// hands out the stat points to spend in the hero panel, the same as earning it in play.
// Going down: the level and experience drop, and the game's own check resets the spent points.
int ExpToReach(Obj hero, int level) {
  int exp = 0;
  Call(hero, "GetExpRequiredForNextLevel", [&](Args& a) { a.Int("levelTest", level - 1); }, [&](Args& a) { exp = a.GetInt("ReturnValue"); });
  return exp;
}

const char* SetLevel(const Ctx&, Obj pc, const Want& w) {
  static Prop level("DunDefHero", "HeroLevel"), exp("DunDefHero", "HeroExperience");
  if (!w.pressed) return nullptr;
  Obj hero = Util::HeroOf(pc);
  if (!hero) return "No hero loaded";
  int cap = 100;
  Call(hero, "GetLevelCap", {}, [&](Args& a) { cap = a.GetInt("ReturnValue", 100); });
  int want = std::clamp((int)w.value, 1, cap), now = level.Get<int32_t>(hero);
  if (want > now) {
    exp.Set<int32_t>(hero, std::max(exp.Get<int32_t>(hero), ExpToReach(hero, want)));
    Call(hero, "HeroLevelUp");
    Log::Info("Set level: experience for level %d given, the level-up is waiting in the hero panel", want);
  } else if (want < now) {
    level.Set<int32_t>(hero, want);
    exp.Set<int32_t>(hero, ExpToReach(hero, want));
    g_addedPoints.erase(hero);
    Call(hero, "CheckPointAllocations");
    SyncHero(pc, hero);
    Log::Info("Set level: hero is now level %d", want);
  }
  return nullptr;
}

const char* kStatNames[] = {"HeroHealthModifier", "HeroSpeedModifier", "HeroDamageModifier", "HeroCastingModifier",
                            "HeroAbilityOneModifier", "HeroAbilityTwoModifier", "HeroDefenseHealthModifier",
                            "HeroDefenseAttackRateModifier", "HeroDefenseDamageModifier", "HeroDefenseAreaOfEffectModifier"};

// The game counts any hero stat over 11500 (points plus gear) as 0, so a hero with strong gear
// could lose a stat entirely. Each stat only gets as many points as fit under the limit.
constexpr int kStatLimit = 11400;

const char* AddSkillPoints(const Ctx&, Obj pc, const Want& w) {
  static std::vector<Prop> stats = [] {
    std::vector<Prop> v;
    for (const char* n : kStatNames) v.emplace_back("DunDefHero", n);
    return v;
  }();
  static ULONGLONG lastCheck = 0;
  static int lastWant = -1;
  if (!w.on && g_addedPoints.empty()) return nullptr;
  Obj hero = Util::HeroOf(pc);
  if (!hero) return nullptr;
  int want = w.on ? (int)w.value : 0;
  // Gear changes move the totals, so look again now and then even when the slider hasn't moved.
  if (want == lastWant && !Every(lastCheck, 2000)) return nullptr;
  lastWant = want;
  auto& added = g_addedPoints[hero];
  bool changed = false;
  for (int i = 0; i < 10; ++i) {
    int total = 0;
    uint8_t stat = (uint8_t)(i + 1);  // LU_HEALTH is 1, in the same order as kStatNames
    Call(hero, "GetStatValue", [&](Args& a) { a.Raw("levelUpValue", &stat, 1); }, [&](Args& a) { total = a.GetInt("ReturnValue"); });
    int room = std::max(0, kStatLimit - (total - added[i]));
    int target = std::clamp(want, 0, room);
    if (target == added[i]) continue;
    stats[i].Set<int32_t>(hero, stats[i].Get<int32_t>(hero) + target - added[i]);
    added[i] = target;
    changed = true;
  }
  bool any = false;
  for (int v : added) any |= v != 0;
  if (!any) g_addedPoints.erase(hero);
  if (!changed) return nullptr;
  SyncHero(pc, hero);
  Log::Info("Add skill points: %+d to every stat that has room under the game's limit", want);
  return nullptr;
}

// While points are added, the game's load-time check would see too many spent points and reset them.
bool OnCheckPointAllocations(Obj self, Obj, uint8_t*, void*, Obj) {
  return g_addedPoints.count(self) != 0;
}

// ---------- Banked mana ----------
// The bank holds numbers bigger than an int, so the game moves mana with its own big-number type.
// ToHDI turns text into one.
bool ToHDI(Obj pc, long long amount, uint8_t out[16]) {
  wchar_t buf[32];
  swprintf(buf, 32, L"%lld", amount);
  bool ok = false;
  Call(pc, "ToHDI", [&](Args& a) { a.Str("In", buf); }, [&](Args& a) { ok = a.GetRaw("ReturnValue", out, 16); });
  return ok;
}

const char* BankedMana(const Ctx&, Obj pc, const Want& w) {
  if (!w.pressed) return nullptr;
  long long current = 0;
  Call(pc, "GetBankedMana", {}, [&](Args& a) { current = a.GetInt("ReturnValue"); });
  long long delta = (long long)w.value - current;
  if (delta == 0) return nullptr;
  uint8_t hdi[16];
  if (!ToHDI(pc, delta > 0 ? delta : -delta, hdi)) return "The game's mana helper is missing";
  if (delta > 0)
    Call(pc, "ClientAddManaToBankHDI", [&](Args& a) {
      a.Raw("ManaAmount", hdi, 16);
      a.Bool("bIgnoreBankLimit", true);
    });
  else
    Call(pc, "RemoveBankedMana", [&](Args& a) { a.Raw("boxInfo", hdi, 16); });
  Log::Info("Banked mana: was %lld, changed by %lld", current, delta);
  return nullptr;
}

// ---------- Wheel o' Fortuna ----------
// The wheel checks the glyphs it landed on with CheckPattern. We answer with the result you picked.
bool OnWheelCheckPattern(Obj self, Obj, uint8_t*, void* result, Obj) {
  static Prop patterns("DunDefPlayerAbility_WheeloFortuna", "myPatterns"), current("DunDefPlayerAbility_WheeloFortuna", "currentPatternIdx");
  Live* l = FindLive("Wheel o' Fortuna result");
  if (!l || !l->on || !result) return false;
  int pick = (int)(l->value.load() + 0.5f);
  if (pick <= 0) return false;
  Obj pc = GameThread::LocalController();
  bool mine = false;
  for (Obj a : Util::Abilities(pc)) mine |= a == self;
  if (!mine) return false;
  int count = Util::ArrayCount(self, patterns.Offset());
  if (count <= 0) return false;
  current.Set<int32_t>(self, std::min(pick - 1, count - 1));
  *static_cast<uint32_t*>(result) = 1;
  return true;
}

// The wheel's results each have a readable Description, the first thing in its GlyphPattern.
// Read them every couple of seconds while you have the wheel, so the row shows names.
std::mutex g_wheelMutex;
std::vector<std::string> g_wheelNames;

const char* WheelNames(const Ctx&, Obj pc, const Want&) {
  static ULONGLONG last = 0;
  static Prop patterns("DunDefPlayerAbility_WheeloFortuna", "myPatterns");
  if (!Util::Every(last, 2000)) return nullptr;
  std::vector<std::string> names;
  static Obj glyph = Find("GlyphPattern", "ScriptStruct");
  if (Obj wheel = Util::AbilityOf(pc, "DunDefPlayerAbility_WheeloFortuna"); wheel && glyph) {
    int stride = Mem::Get<int32_t>(glyph + Layout::Get().propertySize);
    int desc = Layout::PropertyOffset(glyph, "Description");
    uintptr_t data = Mem::Get<uintptr_t>(wheel + patterns.Offset());
    int count = Util::ArrayCount(wheel, patterns.Offset());
    for (int i = 0; data && stride > 0 && desc >= 0 && i < count && i < 16; ++i)
      names.push_back(Util::Narrow(Util::ReadStr(data + i * stride, desc)));
  }
  std::lock_guard lock(g_wheelMutex);
  g_wheelNames = std::move(names);
  return nullptr;
}

std::string WheelLabel(int index) {
  std::lock_guard lock(g_wheelMutex);
  if (index <= 0 || index > (int)g_wheelNames.size()) return {};
  return g_wheelNames[index - 1];
}

const char* Idle(const Ctx&, Obj, const Want&) { return nullptr; }

// ---------- Rename hero ----------
char g_heroName[128] = {};

void RenamePanel(float, float, float, float, float s) {
  Panels::Title("Rename hero");
  Panels::Note("Any name you like. Other players see it.");
  Panels::TextBox("##heroname", g_heroName, sizeof g_heroName, s);
  if (Panels::Button("Apply", s) && g_heroName[0]) {
    std::wstring name = Util::Widen(g_heroName);
    GameThread::Post([name] {
      Obj pc = GameThread::LocalController();
      Call(pc, "ServerUpdateHeroName", [&](Args& a) {
        a.Str("HeroName", name);
        a.Bool("bIsVerified", true);
      });
      Log::Info("Rename hero: sent the new name");
    });
  }
}

}  // namespace

void RegisterHero() {
  Def god;
  god.name = "Demi-god mode";
  god.run = &GodMode;
  god.askHost = true;
  god.install = [] { ScriptHook::WatchAll("DunDefPlayer", "TakeDamage", &OnHeroTakeDamage); };
  Add(god);

  Add("Infinite mana", &InfiniteMana);

  Def cool;
  cool.name = "No cooldowns";
  cool.run = &NoCooldowns;
  cool.localToo = true;
  Add(cool);

  Def speed;
  speed.name = "Run speed";
  speed.run = &RunSpeed;
  speed.localToo = true;
  speed.min = 0.5f, speed.max = 5, speed.step = 0.1f, speed.def = 1.5f;
  speed.fmt = "x %.1f";
  Add(speed);

  Def jump = speed;
  jump.name = "Jump height";
  jump.run = &JumpHeight;
  Add(jump);

  Add("Hover", &Hover);

  Def fly;
  fly.name = "Fly";
  fly.run = &Fly;
  fly.localToo = true;
  Add(fly);

  Def ghost;
  ghost.name = "No clip";
  ghost.run = &NoClip;
  ghost.localToo = true;
  Add(ghost);

  Def level;
  level.name = "Set level";
  level.run = &SetLevel;
  level.oneShot = true;
  level.min = 1, level.max = 100, level.step = 1, level.def = 74;
  Add(level);

  Def points;
  points.name = "Add skill points";
  points.run = &AddSkillPoints;
  points.min = 0, points.max = 10000, points.step = 10, points.def = 100;
  points.fmt = "+%.0f";
  points.install = [] { ScriptHook::Watch("DunDefHero", "CheckPointAllocations", &OnCheckPointAllocations); };
  Add(points);

  Def bank;
  bank.name = "Banked mana";
  bank.run = &BankedMana;
  bank.oneShot = true;
  bank.min = 0, bank.max = 2000000000, bank.step = 100000, bank.def = 1000000;
  Add(bank);

  Def wheel;
  wheel.name = "Wheel o' Fortuna result";
  wheel.run = &WheelNames;
  wheel.label = &WheelLabel;
  wheel.labels = {"Auto", "1", "2", "3", "4", "5", "6", "7", "8", "9", "10", "11", "12", "13", "14", "15", "16"};
  wheel.install = [] { ScriptHook::WatchAll("DunDefPlayerAbility_WheeloFortuna", "CheckPattern", &OnWheelCheckPattern); };
  Add(wheel);

  Def rename;
  rename.name = "Rename hero";
  rename.run = &Idle;
  rename.panel = &RenamePanel;
  Add(rename);
}

}  // namespace Feat
