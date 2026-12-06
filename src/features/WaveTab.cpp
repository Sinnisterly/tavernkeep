// Wave tab: build phase and wave info.
#include <windows.h>

#include <string>

#include "core/Log.h"
#include "features/Feature.h"
#include "features/Scene.h"
#include "features/Util.h"
#include "ue3/Call.h"
#include "ue3/Prop.h"
#include "ue3/ScriptHook.h"

namespace Feat {

std::vector<UE3::Obj> HostileEnemies();

namespace {

using namespace UE3;

Prop g_wave("DunDefGameReplicationInfo", "waveNumber");
Prop g_finalWave("DunDefGameReplicationInfo", "FinalWaveNumber");
Prop g_combat("DunDefGameReplicationInfo", "IsInCombatPhase");

const char* SkipBuild(const Ctx&, Obj pc, const Want& w) {
  if (w.pressed) Call(pc, "ServerWantToSkipBuildPhase", [](Args& a) { a.Bool("WantToSkip", true); });
  return nullptr;
}

const char* StartWave(const Ctx&, Obj pc, const Want& w) {
  if (w.pressed) Call(pc, "ServerActivateCrystal");
  return nullptr;
}

// The build timer is not the replication info's RemainingTime. It lives in the build timer screen
// (UI_BuildTimer.TotalBuildTime), and the host's copy counts it down in Update and tells the
// guests. Putting the number back before each Update holds it still. A skip from the ready
// vote sets it to 0.5, and that one we let through.
float g_heldBuildTime = -1;
ULONGLONG g_holdUntil = 0;  // set each tick while the row is on

bool OnBuildTimerUpdate(Obj self, Obj, uint8_t*, void*, Obj) {
  static Prop total("UI_BuildTimer", "TotalBuildTime");
  if (GetTickCount64() > g_holdUntil) {
    g_heldBuildTime = -1;
    return false;
  }
  float now = total.Get<float>(self);
  if (now <= 0.5f) {
    g_heldBuildTime = -1;
    return false;
  }
  if (g_heldBuildTime < 0) g_heldBuildTime = now;
  total.Set<float>(self, g_heldBuildTime);
  return false;
}

const char* PauseTimer(const Ctx& c, Obj, const Want& w) {
  if (!c.host || !w.on) return nullptr;
  g_holdUntil = GetTickCount64() + 500;
  return nullptr;
}

// Changing waveNumber only changes the number on screen. Which enemies come is decided by the
// map's Kismet, which has a "Skip To Wave" event the game itself fires when a mission starts on a
// later wave. Set its ToWave and fire it, the same way the game does in main.DoWaveSkipping.
std::string g_waveNote;
ULONGLONG g_waveNoteUntil = 0;

const char* WaveNote(const std::string& text) {
  g_waveNote = text;
  g_waveNoteUntil = GetTickCount64() + 5000;
  Log::Info("Set wave: %s", text.c_str());
  return g_waveNote.c_str();
}

const char* SetWave(const Ctx& c, Obj pc, const Want& w) {
  static Prop toWave("DunDef_SeqEvent_SkipToWave", "ToWave");
  static Prop triggers("SequenceEvent", "TriggerCount"), enabled("SequenceEvent", "bEnabled");
  if (!w.pressed) return GetTickCount64() < g_waveNoteUntil ? g_waveNote.c_str() : nullptr;
  if (!c.host || !c.gri) return nullptr;
  if (g_combat.GetBool(c.gri)) return WaveNote("Use it in the build phase, before the wave starts");
  static Obj eventClass = Find("DunDef_SeqEvent_SkipToWave", "Class");
  if (!eventClass) return WaveNote("The game's wave skip event was not found");
  int want = (int)w.value, fired = 0;
  for (int i = 0, n = ObjectCount(); i < n; ++i) {
    Obj e = ObjectAt(i);
    if (!e || ClassOf(e) != eventClass || NameOf(e).rfind("Default__", 0) == 0) continue;
    toWave.Set<int32_t>(e, want);
    triggers.Set<int32_t>(e, 0);  // the game fires it once per map, so clear the count first
    enabled.SetBool(e, true);
    bool ok = false;
    Call(e, "CheckActivate", [&](Args& a) {
      a.Object("InOriginator", pc);
      a.Object("InInstigator", pc);
    }, [&](Args& a) { ok = a.GetBool("ReturnValue"); });
    if (ok) ++fired;
  }
  if (!fired) return WaveNote("This map has no wave skip event");
  return WaveNote("Skipping to wave " + std::to_string(want));
}

// The game counts waves from 1 and its own HUD shows WaveNumber of FinalWaveNumber as they are.
// In the build phase the number is already the wave that's coming.
const char* NextWave(const Ctx& c, Obj, const Want& w) {
  if (!w.on || !c.gri) return nullptr;
  int wave = g_wave.Get<int32_t>(c.gri), last = g_finalWave.Get<int32_t>(c.gri);
  bool combat = g_combat.GetBool(c.gri);
  std::string line = combat ? "Wave " + std::to_string(wave) : "Next: wave " + std::to_string(wave);
  if (last > 0) line += " of " + std::to_string(last);
  Scene::Info(line);
  return nullptr;
}

const char* EnemiesLeft(const Ctx&, Obj, const Want& w) {
  if (!w.on) return nullptr;
  Scene::Info("Enemies left: " + std::to_string(HostileEnemies().size()));
  return nullptr;
}

}  // namespace

void RegisterWave() {
  Add("Skip the build phase", &SkipBuild);
  Add("Start the wave from anywhere", &StartWave);
  Def pause;
  pause.name = "Pause the build timer";
  pause.run = &PauseTimer;
  pause.install = [] { ScriptHook::WatchAll("UI_BuildTimer", "Update", &OnBuildTimerUpdate); };
  Add(pause);

  Def wave;
  wave.name = "Set wave";
  wave.run = &SetWave;
  wave.oneShot = true;
  wave.min = 1, wave.max = 50, wave.step = 1, wave.def = 1;
  Add(wave);

  Add("Next wave preview", &NextWave);
  Add("Enemies left", &EnemiesLeft);
}

}  // namespace Feat
