// World tab: game speed, moving around, the camera and unlocks.
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <map>
#include <mutex>
#include <string>

#include <imgui.h>

#include "core/Log.h"
#include "features/Feature.h"
#include "features/Panels.h"
#include "features/Scene.h"
#include "features/Util.h"
#include "render/Hooks.h"
#include "render/Overlay.h"
#include "ue3/Call.h"
#include "ue3/GameThread.h"
#include "ue3/Layout.h"
#include "ue3/Mem.h"
#include "ue3/Prop.h"
#include "ue3/ScriptHook.h"
#include "ue3/World.h"

namespace Feat {
namespace {

using namespace UE3;
using Util::Every;

Prop g_pawn("Controller", "Pawn");

const char* Idle(const Ctx&, Obj, const Want&) { return nullptr; }

// ---------- Game speed ----------
const char* GameSpeed(const Ctx& c, Obj, const Want& w) {
  static Prop dilation("WorldInfo", "TimeDilation");
  static bool changed = false;
  if (!c.host || !c.world) return nullptr;
  if (w.on) {
    dilation.Set<float>(c.world, w.value);
    changed = true;
  } else if (changed) {
    dilation.Set<float>(c.world, 1.0f);
    changed = false;
  }
  return nullptr;
}

// ---------- Teleport ----------
// A panel of places to jump to. While the menu is closed we keep note of the spot the camera
// points at, so "where you were aiming" still means something once the menu is open (with the
// menu open the camera only sees your own hero).
// The host moves heroes itself. A guest's jump to their aim goes through the host, which traces
// from the guest's hero along the guest's view. Other places need the host to be you.
struct Spot {
  std::string name;
  Scene::Vec loc;
};

std::mutex g_spotsMutex;
std::vector<Spot> g_saved, g_places;  // places: crystals and other heroes, refreshed while the panel is open
Scene::Vec g_aim{};
bool g_hasAim = false;
ULONGLONG g_lastPlaces = 0;

void MoveHero(Obj pawn, Scene::Vec to) {
  to.z += 120;  // stand on the spot rather than in it
  Call(pawn, "SetLocation", [&](Args& a) { a.Raw("NewLocation", &to, 12); });
}

bool GuestAim(Obj pc, Obj pawn, Scene::Vec& out) {
  static Prop rotation("Actor", "Rotation"), eye("Pawn", "BaseEyeHeight");
  struct Rot {
    int pitch, yaw, roll;
  };
  Rot rot = rotation.Get<Rot>(pc);
  Scene::Vec start = Util::Location(pawn);
  start.z += eye.Get<float>(pawn);
  const float k = 3.14159265f * 2 / 65536.0f;
  float p = rot.pitch * k, y = rot.yaw * k;
  Scene::Vec end{start.x + std::cos(p) * std::cos(y) * 20000, start.y + std::cos(p) * std::sin(y) * 20000, start.z + std::sin(p) * 20000};
  bool hit = false;
  Call(pawn, "Trace",
       [&](Args& a) {
         a.Raw("TraceEnd", &end, 12);
         a.Raw("TraceStart", &start, 12);
         a.Bool("bTraceActors", false);
       },
       [&](Args& a) {
         Scene::Vec loc{};
         if (a.GetRaw("HitLocation", &loc, 12) && (loc.x || loc.y || loc.z)) out = loc, hit = true;
       });
  return hit;
}

void RefreshPlaces(Obj pc) {
  std::vector<Spot> out;
  int n = 0;
  for (Obj core : World::All("DunDefCrystalCore"))
    out.push_back({"Crystal " + std::to_string(++n), Util::Location(core)});
  Obj mine = g_pawn.Get<Obj>(pc);
  for (Obj hero : World::All("DunDefPlayer")) {
    if (hero == mine || !World::Alive(hero)) continue;
    static Prop pri("Pawn", "PlayerReplicationInfo"), name("PlayerReplicationInfo", "PlayerName");
    std::string who = Util::Narrow(Util::ReadStr(pri.Get<Obj>(hero), name.Offset()));
    out.push_back({"Hero: " + (who.empty() ? std::string("player") : who), Util::Location(hero)});
  }
  std::lock_guard lock(g_spotsMutex);
  g_places = std::move(out);
}

const char* Teleport(const Ctx& c, Obj pc, const Want& w) {
  static ULONGLONG lastAim = 0;
  Obj pawn = g_pawn.Get<Obj>(pc);
  if (pc == c.pc) {
    static Obj lastPc = 0;
    if (pc != lastPc) {  // a new map: the saved spots belonged to the old one
      lastPc = pc;
      std::lock_guard lock(g_spotsMutex);
      g_saved.clear();
      g_places.clear();
      g_hasAim = false;
    }
    if (!Overlay::IsBlockingInput() && pawn && Every(lastAim, 100)) {
      Scene::Vec at;
      bool hit = Util::AimPoint(pc, at);
      std::lock_guard lock(g_spotsMutex);
      if (hit) g_aim = at;
      g_hasAim = hit;
    }
    if (OpenPanel() && std::string(OpenPanel()) == "Teleport" && Every(g_lastPlaces, 1000)) RefreshPlaces(pc);
  }
  if (!w.pressed || !c.host || !pawn) return nullptr;
  Scene::Vec target;
  bool hit;
  if (pc == c.pc) {
    std::lock_guard lock(g_spotsMutex);
    hit = g_hasAim, target = g_aim;
  } else {
    hit = GuestAim(pc, pawn, target);
  }
  if (hit) MoveHero(pawn, target);
  return nullptr;
}

void TeleportPanel(float, float, float, float, float s) {
  bool host = UE3::Game::CurrentRole() != UE3::Game::Role::Guest;
  std::vector<Spot> saved, places;
  bool hasAim;
  {
    std::lock_guard lock(g_spotsMutex);
    saved = g_saved, places = g_places, hasAim = g_hasAim;
  }
  Panels::Title("Teleport");
  if (Panels::Button("Go where you were aiming", s, true)) {
    if (Live* l = FindLive("Teleport")) l->presses++;
  }
  Panels::Note(hasAim || !host ? "The spot your camera pointed at before you opened the menu."
                               : "Close the menu, look at a spot, then open it again.");
  if (!host) {
    Panels::Note("As a guest only this jump works, and the host has to run Tavernkeep too.");
    return;
  }
  auto go = [](Scene::Vec to) {
    GameThread::Post([to] {
      Obj pawn = g_pawn.Get<Obj>(GameThread::LocalController());
      if (pawn) MoveHero(pawn, to);
    });
  };
  if (Panels::Button("Save this spot", s)) {
    GameThread::Post([] {
      Obj pawn = g_pawn.Get<Obj>(GameThread::LocalController());
      if (!pawn) return;
      Scene::Vec at = Util::Location(pawn);
      at.z -= 100;  // MoveHero lifts it again
      std::lock_guard lock(g_spotsMutex);
      g_saved.push_back({"Spot " + std::to_string(g_saved.size() + 1), at});
    });
  }
  Panels::BeginList("spots", 330);
  int i = 0;
  for (auto& sp : saved)
    if (Panels::Item(("saved" + std::to_string(i++)).c_str(), sp.name.c_str(), "Saved", false, ImTextureID_Invalid)) go(sp.loc);
  for (auto& sp : places)
    if (Panels::Item(("place" + std::to_string(i++)).c_str(), sp.name.c_str(), "", false, ImTextureID_Invalid)) go(sp.loc);
  Panels::EndList();
  if (saved.empty() && places.empty()) Panels::Note("Nothing here yet. Saved spots last until you leave the map.");
}

// ---------- Map events ----------
// Maps fire scripted events by name (console events). The panel lists the ones in this map.
std::mutex g_eventsMutex;
std::vector<std::string> g_events;
ULONGLONG g_lastEvents = 0;

void RefreshEvents() {
  static Obj consoleEvent = Find("SeqEvent_Console", "Class", "Engine");
  static Prop eventName("SeqEvent_Console", "ConsoleEventName");
  std::vector<std::string> out;
  for (int i = 0, n = ObjectCount(); i < n; ++i) {
    Obj o = ObjectAt(i);
    if (!o || ClassOf(o) != consoleEvent || NameOf(o).rfind("Default__", 0) == 0) continue;
    std::string name = NameText(Mem::Get<int32_t>(o + eventName.Offset()));
    if (!name.empty() && name != "None" && std::find(out.begin(), out.end(), name) == out.end()) out.push_back(name);
  }
  std::lock_guard lock(g_eventsMutex);
  g_events = std::move(out);
}

void EventsPanel(float, float, float, float, float s) {
  if (GetTickCount64() - g_lastEvents > 10000) {  // walks every object, so not too often
    g_lastEvents = GetTickCount64();
    GameThread::Post(&RefreshEvents);
  }
  std::vector<std::string> events;
  {
    std::lock_guard lock(g_eventsMutex);
    events = g_events;
  }
  Panels::Title("Map events");
  Panels::Note("Scripted events this map has. What each one does is up to the map, so try them and see.");
  if (events.empty()) {
    Panels::Note("This map has none.");
    return;
  }
  Panels::BeginList("events", 470);
  for (auto& e : events)
    if (Panels::Item(e.c_str(), e.c_str(), "Click to fire it", false)) {
      std::string name = e;
      GameThread::Post([name] {
        Call(GameThread::LocalController(), "ServerCauseEvent", [&](Args& a) { a.Name("EventName", name.c_str()); });
        Log::Info("Map events: fired %s", name.c_str());
      });
    }
  Panels::EndList();
  (void)s;
}

// ---------- Free camera ----------
// The camera stores where it looks from in FillCameraCache. While this is on we hand it our own
// spot instead. Look around with the mouse as usual, move with I J K L, U and O for up and down,
// Shift to go faster.
Scene::Vec g_camPos;
bool g_camActive = false;
ULONGLONG g_camLast = 0;

bool KeyDown(int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; }

bool OnFillCameraCache(Obj, Obj, uint8_t* locals, void*, Obj) {
  Live* l = FindLive("Free camera");
  if (!l || !l->on) {
    if (g_camActive) Hooks::BlockCameraKeys(false);
    g_camActive = false;
    return false;
  }
  struct Pov {
    float x, y, z;
    int pitch, yaw, roll;
    float fov;
  };
  // NewPOV is an out parameter at the start of locals. The body copies from the caller's variable.
  (void)locals;
  Pov* pov = reinterpret_cast<Pov*>(ScriptHook::OutParam(0));
  if (!pov) return false;
  ULONGLONG now = GetTickCount64();
  if (!g_camActive) {
    g_camPos = {pov->x, pov->y, pov->z};
    g_camActive = true;
    Hooks::BlockCameraKeys(true);
    Log::Info("Free camera: flying, I J K L U O and Shift are kept from the game");
    g_camLast = now;
  }
  float dt = std::min((now - g_camLast) / 1000.0f, 0.1f);
  g_camLast = now;
  if (!Overlay::IsBlockingInput()) {
    const float k = 3.14159265f * 2 / 65536.0f;
    float p = pov->pitch * k, y = pov->yaw * k;
    Scene::Vec fwd{std::cos(p) * std::cos(y), std::cos(p) * std::sin(y), std::sin(p)}, right{-std::sin(y), std::cos(y), 0};
    float speed = (KeyDown(VK_SHIFT) ? 3000.0f : 900.0f) * dt;
    float f = (KeyDown('I') ? 1.0f : 0) - (KeyDown('K') ? 1.0f : 0);
    float r = (KeyDown('L') ? 1.0f : 0) - (KeyDown('J') ? 1.0f : 0);
    float u = (KeyDown('U') ? 1.0f : 0) - (KeyDown('O') ? 1.0f : 0);
    g_camPos.x += (fwd.x * f + right.x * r) * speed;
    g_camPos.y += (fwd.y * f + right.y * r) * speed;
    g_camPos.z += (fwd.z * f) * speed + u * speed;
  }
  pov->x = g_camPos.x;
  pov->y = g_camPos.y;
  pov->z = g_camPos.z;
  return false;
}

// ---------- Hide the HUD ----------
const char* HideHud(const Ctx&, Obj pc, const Want& w) {
  static Prop hud("PlayerController", "myHUD"), show("HUD", "bShowHUD");
  static bool changed = false;
  Obj h = hud.Get<Obj>(pc);
  if (!h) return nullptr;
  if (w.on) {
    show.SetBool(h, false);
    changed = true;
  } else if (changed) {
    show.SetBool(h, true);
    changed = false;
  }
  return nullptr;
}

// ---------- No screen shake or fades ----------
bool OnShakeOrFade(Obj self, Obj, uint8_t*, void*, Obj) {
  Live* l = FindLive("No screen shake or fades");
  return l && l->on && self == GameThread::LocalController();
}

bool OnCameraShake(Obj, Obj, uint8_t*, void*, Obj) {
  Live* l = FindLive("No screen shake or fades");
  return l && l->on;
}

// ---------- On-screen text ----------
// Text placed in the world where you were looking, drawn by our overlay. Only you see it.
struct Placed {
  Scene::Vec pos;
  std::string text;
};
std::mutex g_textMutex;
std::vector<Placed> g_texts;
char g_newText[128] = {};

const char* ShowTexts(const Ctx&, Obj, const Want&) {
  std::lock_guard lock(g_textMutex);
  for (auto& t : g_texts) {
    Scene::Mark m;
    m.kind = Scene::Kind::Text;
    m.pos = t.pos;
    m.label = t.text;
    m.col = IM_COL32(255, 211, 90, 255);
    Scene::Add(m);
  }
  return nullptr;
}

void TextPanel(float, float, float, float, float s) {
  Panels::Title("On-screen text");
  Panels::Note("Type something, then look where you want it and press Place.");
  Panels::TextBox("##worldtext", g_newText, sizeof g_newText, s);
  if (Panels::Button("Place", s) && g_newText[0]) {
    std::string text = g_newText;
    GameThread::Post([text] {
      Scene::Vec at;
      Obj pc = GameThread::LocalController();
      if (!Util::AimPoint(pc, at)) at = Util::Location(g_pawn.Get<Obj>(pc));
      at.z += 60;
      std::lock_guard lock(g_textMutex);
      g_texts.push_back({at, text});
    });
  }
  if (Panels::Button("Clear all", s, false)) {
    std::lock_guard lock(g_textMutex);
    g_texts.clear();
  }
}

// ---------- Use from a distance ----------
// The forge and the tavern keeper open their menus through Client_Activate on your own PC, then
// tell the server you are using the forge. The host can also run the server side directly.
// Item pickups and chests are checked for range by the server, so they are left out.
struct Usable {
  Obj actor;
  std::string name;
};
std::mutex g_usableMutex;
std::vector<Usable> g_usable;
ULONGLONG g_lastUsable = 0;

void RefreshUsable() {
  std::vector<Usable> out;
  int n = 0;
  for (Obj f : World::All("DunDefForge")) out.push_back({f, "Forge " + std::to_string(++n)});
  n = 0;
  for (Obj b : World::All("DunDefNPC_BarKeep")) out.push_back({b, "Tavern keeper shop " + std::to_string(++n)});
  std::lock_guard lock(g_usableMutex);
  g_usable = std::move(out);
}

const char* UseFromDistance(const Ctx&, Obj, const Want&) {
  if (OpenPanel() && std::string(OpenPanel()) == "Use from a distance" && Every(g_lastUsable, 1000)) RefreshUsable();
  return nullptr;
}

void UsePanel(float, float, float, float, float s) {
  std::vector<Usable> list;
  {
    std::lock_guard lock(g_usableMutex);
    list = g_usable;
  }
  Panels::Title("Use from a distance");
  Panels::Note("Pick one to open its menu from where you stand. The menu opens behind this one, so close Tavernkeep to use it.");
  Panels::BeginList("usable", 360);
  for (auto& u : list) {
    char id[32];
    snprintf(id, sizeof id, "%p", (void*)u.actor);
    if (!Panels::Item(id, u.name.c_str(), "", false, ImTextureID_Invalid)) continue;
    Obj actor = u.actor;
    GameThread::Post([actor] {
      if (!World::Alive(actor)) return;
      Obj pc = GameThread::LocalController();
      bool host = UE3::Game::CurrentRole() != UE3::Game::Role::Guest;
      if (host) {
        Call(actor, "Server_Activate", [&](Args& a) { a.Object("PC", pc); });
      } else {
        Call(actor, "Client_Activate", [&](Args& a) { a.Object("PC", pc); });
        Call(pc, "ServerSetInForgeUI", [&](Args& a) { a.Bool("inForgeUI", true); });
      }
      Log::Info("Use from a distance: opened %s", NameOf(actor).c_str());
    });
  }
  Panels::EndList();
  if (list.empty()) Panels::Note("Nothing to use in this map. The forge and shop are in the tavern.");
}

// ---------- Unlock maps and difficulties ----------
// The hero manager lists every campaign map. AddProgress unlocks a map and AddBeatenLevel marks
// it beaten, for each difficulty (0 to 5, Easy to Ruthless). Both are what the game's own
// unlock-all command used, and they save to your own profile. As a guest the game also sends
// your progress to the host when you join, so nothing extra is needed there.
const char* UnlockMaps(const Ctx&, Obj, const Want& w) {
  static Prop entries("DunDefHeroManager", "CampaignLevelEntries");
  if (!w.pressed) return nullptr;
  Obj hm = Util::HeroManager();
  static Obj entryStruct = Find("CampaignLevelEntry", "ScriptStruct");
  Obj tagProp = entryStruct ? Layout::FindProperty(entryStruct, "EntryIdentifierTag") : 0;
  if (!hm || !tagProp) return "The game's map list was not found";
  int tagOff = Mem::Get<int32_t>(tagProp + Layout::Get().offset);
  int stride = Mem::Get<int32_t>(entryStruct + Layout::Get().propertySize);
  struct { uint32_t data; int32_t num, max; } arr{};
  if (!Mem::Read(hm + entries.Offset(), arr) || !arr.data || arr.num <= 0 || arr.num > 500 || stride <= 0) return "The game's map list is empty";
  int user = 0;
  Call(hm, "GetPrimaryUserID", {}, [&](Args& a) { user = a.GetInt("ReturnValue"); });
  BackUpSaves();
  int maps = 0;
  for (int i = 0; i < arr.num; ++i) {
    std::wstring tag = Util::ReadStr(arr.data + i * stride, tagOff);
    if (tag.empty()) continue;
    for (uint8_t d = 0; d < 6; ++d) {
      Call(hm, "AddProgress", [&](Args& a) {
        a.Str("nextLevel", tag);
        a.Raw("difficulty", &d, 1);
        a.Int("UserID", user);
        a.Bool("bForce", true);
      });
      Call(hm, "AddBeatenLevel", [&](Args& a) {
        a.Str("thisLevel", tag);
        a.Raw("difficulty", &d, 1);
        a.Int("UserID", user);
        a.Bool("bForce", true);
        a.Bool("bDontRefreshEquipmentDropEntries", d < 5);
      });
    }
    ++maps;
  }
  Log::Info("Unlock maps and difficulties: %d maps on every difficulty", maps);
  return maps ? nullptr : "No maps found";
}

// ---------- Tab stays the minimap key ----------
// The game's config makes Tab the console's typing key. The game normally keeps the console off
// Tab, but in redux it can take Tab over from the minimap. While the console is closed this sends
// Tab on to the game. Only the closed console's own handler is watched, so Tab still works
// inside the console once F1 has opened it.
bool OnConsoleKey(Obj, Obj, uint8_t* locals, void* result, Obj) {
  static int tab = FindName("Tab");
  if (tab < 0 || !locals || Mem::Get<int32_t>((uintptr_t)locals + 4) != tab) return false;
  if (result) *static_cast<uint32_t*>(result) = 0;  // not used, let the game have it
  return true;
}

// ---------- Unlock costumes and heroes ----------
// The hero manager keeps the full list of hero types, the same list the game's own unlock-all
// command uses. UnlockCostume adds each one to our profile and saves it. Some costumes are
// ranked-only and are still hidden in open games, so after a press the game's two checks also
// answer "unlocked" for the rest of the session.
std::atomic<bool> g_unlockedAll{false};

bool OnUnlockCheck(Obj, Obj, uint8_t*, void* result, Obj) {
  if (!g_unlockedAll || !result) return false;
  *static_cast<uint32_t*>(result) = 1;
  return true;
}

std::vector<Obj> HeroTypes() {
  static Prop templates("DunDefHeroManager", "HeroTemplates");
  std::vector<Obj> out;
  if (Obj hm = Util::HeroManager()) out = Util::ObjArray(hm, templates.Offset());
  if (!out.empty()) return out;
  // Fallback: hero types loaded from the game's packages.
  static Obj heroClass = Find("DunDefHero", "Class");
  static Obj packageClass = Find("Package", "Class", "Core");
  for (int i = 0, n = ObjectCount(); i < n; ++i) {
    Obj o = ObjectAt(i);
    if (!o || !World::IsA(o, heroClass) || ClassOf(OuterOf(o)) != packageClass) continue;
    if (NameOf(o).rfind("Default__", 0) != 0) out.push_back(o);
  }
  return out;
}

const char* UnlockCostumes(const Ctx&, Obj pc, const Want& w) {
  static Prop costumes("DunDefHero", "HeroCostumes");
  if (!w.pressed) return nullptr;
  int heroes = 0, outfits = 0;
  for (Obj o : HeroTypes()) {
    if (!o) continue;
    Call(pc, "UnlockCostume", [&](Args& a) {
      a.Object("ForHeroArchetype", o);
      a.Int("costumeIndex", 0);
      a.Bool("bNotifyUser", false);
      a.Bool("bIsHeroUnlock", true);
    });
    ++heroes;
    int count = Util::ArrayCount(o, costumes.Offset());
    for (int c = 1; c < count && c < 64; ++c) {
      Call(pc, "UnlockCostume", [&](Args& a) {
        a.Object("ForHeroArchetype", o);
        a.Int("costumeIndex", c);
        a.Bool("bNotifyUser", false);
      });
      ++outfits;
    }
  }
  g_unlockedAll = heroes > 0;
  Log::Info("Unlock costumes and heroes: %d heroes, %d costumes", heroes, outfits);
  return heroes ? nullptr : "No hero types loaded yet. Try in the tavern";
}

}  // namespace

void RegisterWorld() {
  Def speed;
  speed.name = "Game speed";
  speed.run = &GameSpeed;
  speed.min = 0.1f, speed.max = 5, speed.step = 0.1f, speed.def = 2;
  speed.fmt = "x %.1f";
  Add(speed);

  Def tele;
  tele.name = "Teleport";
  tele.run = &Teleport;
  tele.panel = &TeleportPanel;
  Add(tele);

  Def use;
  use.name = "Use from a distance";
  use.run = &UseFromDistance;
  use.panel = &UsePanel;
  Add(use);

  Def events;
  events.name = "Map events";
  events.run = &Idle;
  events.panel = &EventsPanel;
  Add(events);

  Def cam;
  cam.name = "Free camera";
  cam.run = &Idle;
  cam.install = [] {
    ScriptHook::WatchAll("Camera", "FillCameraCache", &OnFillCameraCache);
    ScriptHook::WatchAll("Console", "InputKey", &OnConsoleKey);  // always on, see OnConsoleKey
  };
  Add(cam);

  Add("Hide the HUD", &HideHud);

  Def shake;
  shake.name = "No screen shake or fades";
  shake.run = &Idle;
  shake.install = [] {
    for (const char* f : {"ClientPlayCameraShake", "ClientPlayCameraAnim", "ClientSetCameraFade"})
      ScriptHook::WatchAll("PlayerController", f, &OnShakeOrFade);
    ScriptHook::WatchAll("GamePlayerController", "ClientColorFade", &OnShakeOrFade);
    ScriptHook::WatchAll("Camera", "PlayCameraShake", &OnCameraShake);
    ScriptHook::WatchAll("Camera", "PlayCameraAnim", &OnCameraShake);
  };
  Add(shake);

  Def text;
  text.name = "On-screen text";
  text.run = &ShowTexts;
  text.panel = &TextPanel;
  Add(text);

  Def maps;
  maps.name = "Unlock maps and difficulties";
  maps.run = &UnlockMaps;
  Add(maps);

  Def unlock;
  unlock.name = "Unlock costumes and heroes";
  unlock.run = &UnlockCostumes;
  unlock.install = [] {
    ScriptHook::WatchAll("DunDefHero", "IsCostumeUnlocked", &OnUnlockCheck);
    ScriptHook::WatchAll("DunDefHero", "IsHeroUnlocked", &OnUnlockCheck);
  };
  Add(unlock);
}

}  // namespace Feat
