#pragma once
#include <atomic>
#include <mutex>
#include <string>
#include <vector>

#include "render/Skin.h"
#include "ue3/Core.h"
#include "ue3/Game.h"

// Every menu row that does something is a Def here. The menu writes what you want into Live,
// and the feature's run function reads it on the game thread each player tick.
namespace Feat {

using UE3::Obj;

// Looked up once per tick on the game thread and handed to every feature.
struct Ctx {
  Obj pc = 0;     // your DunDefPlayerController
  Obj pawn = 0;   // your hero, 0 while dead or in menus
  Obj world = 0;  // WorldInfo
  Obj gri = 0;    // the game's replication info (wave, timers)
  UE3::Game::Role role = UE3::Game::Role::Unknown;
  bool host = false;  // solo or hosting: we can change the game directly
};

// What the menu asks for. For Host helps rows run by the host for a guest, this is the guest's request.
struct Want {
  bool on = false;
  float value = 0;
  bool pressed = false;  // a button was pressed since the last tick
};

// The run function. target is the controller it applies to: yours, or a guest's when the host helps.
// Return nullptr when it works, or a short reason shown on the row when it can't right now.
using RunFn = const char* (*)(const Ctx& c, Obj target, const Want& w);

// A one-off job with more detail than a row's on, value and press: which enemy or tower (its
// object name and its package's name, as raw name entries), a spot in the world and two numbers.
// A guest's order goes to the host with the same Host helps call. The host runs it.
struct Order {
  Obj pc = 0;                 // who asked. Left 0 when you send one, filled in for you
  int32_t name[2] = {}, outer[2] = {};  // name table index and number, as UE3 keeps them
  float at[3] = {};
  float a = 0, b = 0;
};
using OrderFn = void (*)(const Ctx& c, const Order& o);

// Sets an order's name and outer from a template object.
void OrderPick(Order& o, Obj tmpl);
// True when obj's own name and its outer's name are the ones in the order.
bool OrderMatches(const Order& o, Obj obj);

struct Def {
  const char* name = "";  // must match the row name in render/Features.h
  RunFn run = nullptr;
  void (*install)() = nullptr;  // once, after the engine hooks are in (script watches)
  // Sliders step with the arrows. Shift steps ten at a time.
  float min = 0, max = 0, step = 1, def = 0;
  std::vector<const char*> labels;  // named steps instead of numbers (value is the index)
  // Names only the game knows (read at run time). Any thread. Empty falls back to labels.
  std::string (*label)(int index) = nullptr;
  const char* fmt = "%.0f";          // number format when there are no labels
  // A slider that does its thing once when clicked, then turns itself off (drop mana, set level).
  bool oneShot = false;
  // For Host helps rows: a guest also runs it on their own PC (speed has to match on both ends).
  bool localToo = false;
  // A guest runs its own route, and also asks the host in case the host runs Tavernkeep and can
  // do it better. The row only greys out if its own route says so.
  bool askHost = false;
  // A button that opens a panel beside the menu instead of counting a press. Drawn with ImGui
  // on the render thread, so it only reads snapshots and posts work to the game thread.
  void (*panel)(float x0, float y0, float x1, float y1, float s) = nullptr;
  // Runs orders sent with SendOrder, on the host. Guests' orders arrive here too.
  OrderFn order = nullptr;
};

// Any thread. Runs the row's order on the next tick: right away as host, sent to the host as a
// guest. Returns false as a guest whose host doesn't run Tavernkeep, since nobody would run it.
bool SendOrder(const char* row, const Order& o);

// The menu's side of a row. Written by the menu thread, read on the game thread.
struct Live {
  std::atomic<bool> on{false};
  std::atomic<float> value{0};
  std::atomic<int> presses{0};
  std::atomic<const char*> why{nullptr};
};

// True while you, or the guest the host is running a row for, has the row on. Hooks use this.
// Host side it covers guests whose requests came in through Host helps.
bool WantsOn(const char* row, Obj pc);
float WantValue(const char* row, Obj pc);

// The controller whose actor this is: the controller itself, or the pawn's controller.
Obj ControllerOf(Obj actor);

// Each tab's file registers its rows.
void RegisterHero();
void RegisterDefense();
void RegisterCombat();
void RegisterWave();
void RegisterLoot();
void RegisterEsp();
void RegisterWorld();
void RegisterSaves();
void RegisterSpawn();

void Add(Def d);
// Short form for rows with only a run function.
inline void Add(const char* name, RunFn run) { Def d; d.name = name; d.run = run; Add(d); }

// Menu side.
const Def* FindDef(const char* name);
Live* FindLive(const char* name);
std::string ValueText(const char* name);
void Step(const char* name, int dir, bool big);
void ResetAll();
// How the row works right now, for its badge: the plan's badge, or Host while you host.
Skin::Badge BadgeNow(const char* name, Skin::Badge planned);

// Startup: registers everything and hooks the tick. Call after the engine hooks are in.
void Start();

// The row whose panel is open, or nullptr.
const char* OpenPanel();
void SetOpenPanel(const char* row);

// Copies the hero save to a dated backup folder (same as the Back up now row).
void BackUpSaves();

// For Host helps rows as a guest: whether the host answered that it runs Tavernkeep too.
bool HostHasMenu();

// The aim keys from the Hotkeys page. Any thread.
void PressRow(const char* name);
void RepeatLastSpawn();
// Game thread, each tick: shows in the world what the aim rows would hit while the menu is open.
void AimMarks(const Ctx& c);

}  // namespace Feat
