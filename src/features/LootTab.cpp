// Loot tab: mana, free shopping, and the item tools.
#include <algorithm>
#include <memory>
#include <cmath>
#include <cstdlib>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <string>

#include <imgui.h>

#include "core/Log.h"
#include "features/Feature.h"
#include "features/Panels.h"
#include "features/Util.h"
#include "render/Icons.h"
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

// ---------- Mana ----------
const char* PullMana(const Ctx&, Obj pc, const Want& w) {
  static ULONGLONG last = 0;
  if (!w.on || !Every(last, 300)) return nullptr;
  int n = 0;
  for (Obj token : World::All("DunDefManaToken")) {
    Call(pc, "ServerCollectManaToken", [&](Args& a) { a.Object("Token", token); });
    if (++n >= 30) break;  // plenty per go, the rest come next time
  }
  return nullptr;
}

const char* DropMana(const Ctx&, Obj pc, const Want& w) {
  if (!w.pressed) return nullptr;
  Call(pc, "ServerDropMana", [&](Args& a) {
    a.Int("howMuch", (int)w.value);
    a.Bool("bNotFromPlayer", true);
    a.Bool("bDontPlayAnimation", true);
  });
  return nullptr;
}

// ---------- Free shopping, crafting and trade gifts ----------
// Every way of paying from the bank ends in RemoveBankedMana on your own controller. Which
// row covers it depends on the class of the script that asked: the forge is the item itself,
// trades are TradeManager, and the tavern shop, player shop, respec and rename are the rest.
std::string CallerClass(Obj caller) {
  for (int i = 0; caller && i < 4; ++i) {
    if (NameOf(ClassOf(caller)) == "Class") return NameOf(caller);
    caller = OuterOf(caller);
  }
  return {};
}

bool OnRemoveBankedMana(Obj self, Obj, uint8_t*, void*, Obj caller) {
  if (self != GameThread::LocalController()) return false;
  std::string cls = CallerClass(caller);
  const char* row = nullptr;
  if (cls.rfind("HeroEquipment", 0) == 0) row = "Free crafting";
  else if (cls == "TradeManager") row = "Trade gifts";
  else if (cls == "UI_DropMana" || cls == "DunDefPlayerController" || cls.empty()) row = nullptr;  // dropping or console, not a purchase
  else row = "Free shopping";
  static std::set<std::string> logged;
  if (logged.insert(cls).second) Log::Info("Bank spend asked by %s (%s)", cls.empty() ? "native code" : cls.c_str(), row ? row : "left alone");
  return row && WantsOn(row, self);
}

// The redux forges (the Void forge and the Divine forge above it) take crystals from your item box
// instead of mana. Both go through the item panel: GetVoidShardAmount counts the crystals the
// forge wants (its VoidShardArchtype) and ConsumeItems takes them. With Free crafting on, the count
// always says plenty and nothing is taken. It all runs on your own PC, so it works as a guest too.
constexpr int kPlentyOfCrystals = 9999;

bool OnCrystalCount(Obj, Obj, uint8_t*, void* result, Obj) {
  if (!result || !WantsOn("Free crafting", GameThread::LocalController())) return false;
  *static_cast<int32_t*>(result) = kPlentyOfCrystals;
  return true;
}

bool OnConsumeCrystals(Obj self, Obj, uint8_t* locals, void*, Obj) {
  if (!WantsOn("Free crafting", GameThread::LocalController())) return false;
  static Prop crystal("UI_EquipmentInfo_New", "VoidShardArchtype");
  Obj kind = crystal.Get<Obj>(self);
  Log::Info("Free crafting: the forge wanted %d %s, none were taken", Mem::Get<int32_t>((uintptr_t)locals),
            kind ? Util::Readable(kind).c_str() : "crystals");
  return true;
}

const char* Idle(const Ctx&, Obj, const Want&) { return nullptr; }

// ---------- Item tools ----------
// The panels read a snapshot the game thread fills in while a panel is open.
struct ItemInfo {
  Obj obj = 0;
  int index = -1;  // place in the hero's gear list
  std::string name, sub;
  Obj texture = 0;
  int level = 0, damage = 0;
  int stats[11] = {};
};

std::mutex g_mutex;
std::vector<ItemInfo> g_gear, g_templates;
std::vector<std::string> g_statNames;
ULONGLONG g_lastGear = 0, g_lastTemplates = 0;
std::atomic<bool> g_refreshQueued{false};

Prop g_heroGear("DunDefHero", "HeroEquipments");
Prop g_heroStatNames("DunDefHero", "StatNames");
Prop g_level("HeroEquipmentNative", "Level");
Prop g_damage("HeroEquipmentNative", "WeaponDamageBonus");
Prop g_stats("HeroEquipmentNative", "StatModifiers");

std::string FullName(Obj item) {
  std::wstring name;
  Call(item, "GetFullEquipmentName", {}, [&](Args& a) { name = a.GetStr("ReturnValue"); });
  std::string out = Util::Narrow(name);
  return out.empty() ? Util::Readable(item) : out;
}

// The name a player sees for an item template, without a level or custom name.
std::string ShownName(Obj item) {
  std::wstring name;
  Call(item, "GetEquipmentName", {}, [&](Args& a) { name = a.GetStr("ReturnValue"); });
  std::string out = Util::Narrow(name);
  while (!out.empty() && out.back() == ' ') out.pop_back();
  return out.empty() ? Util::Readable(item) : out;
}

Obj IconTexture(Obj item) {
  Obj icon = 0;
  Call(item, "GetEquipmentIcon", {}, [&](Args& a) { icon = a.GetObj("ReturnValue"); });
  return Icons::TextureOf(icon);
}

ItemInfo Describe(Obj item, int index) {
  ItemInfo i;
  i.obj = item;
  i.index = index;
  i.name = FullName(item);
  i.texture = IconTexture(item);
  i.level = g_level.Get<int32_t>(item);
  i.damage = g_damage.Get<int32_t>(item);
  for (int s = 0; s < 11; ++s) i.stats[s] = Mem::Get<int32_t>(item + g_stats.Offset() + s * 4);
  i.sub = "Level " + std::to_string(i.level);
  return i;
}

// Item templates live in the game's packages, not in the map. Only ones the game has loaded
// right now show up, which in the tavern is most of them.
void RefreshTemplates() {
  static Obj equipClass = Find("HeroEquipment", "Class");
  static Obj packageClass = Find("Package", "Class", "Core");
  std::vector<ItemInfo> out;
  std::set<std::string> seen;
  for (int i = 0, n = ObjectCount(); i < n && out.size() < 3000; ++i) {
    Obj o = ObjectAt(i);
    if (!o || !World::IsA(o, equipClass)) continue;
    if (ClassOf(OuterOf(o)) != packageClass) continue;
    if (NameOf(o).rfind("Default__", 0) == 0) continue;
    std::string name = ShownName(o);
    if (name.empty() || !seen.insert(name + "|" + NameOf(ClassOf(o))).second) continue;
    ItemInfo info;
    info.obj = o;
    info.name = name;
    info.sub = Util::Readable(o);  // the template's own name, to tell apart items that share a shown name
    if (info.sub == name) info.sub.clear();
    info.texture = IconTexture(o);
    out.push_back(info);
  }
  std::sort(out.begin(), out.end(), [](const ItemInfo& a, const ItemInfo& b) { return a.name < b.name; });
  std::lock_guard lock(g_mutex);
  g_templates = std::move(out);
}

void RefreshGear() {
  Obj pc = GameThread::LocalController();
  Obj hero = Util::HeroOf(pc);
  std::vector<ItemInfo> gear;
  std::vector<std::string> names;
  if (hero) {
    auto items = Util::ObjArray(hero, g_heroGear.Offset());
    for (int i = 0; i < (int)items.size(); ++i)
      if (items[i]) gear.push_back(Describe(items[i], i));
    for (int s = 0; s < 11; ++s) names.push_back(Util::Narrow(Util::ReadStr(hero, g_heroStatNames.Offset() + s * 12)));
  }
  std::lock_guard lock(g_mutex);
  g_gear = std::move(gear);
  g_statNames = std::move(names);
}

// Called from a panel every frame. Asks the game thread for fresh lists now and then.
void WantFresh(bool templates) {
  ULONGLONG now = GetTickCount64();
  ULONGLONG& last = templates ? g_lastTemplates : g_lastGear;
  if (now - last < (templates ? 5000u : 1000u)) return;
  // The template scan walks every object in the game and asks each item for its name and icon,
  // which is a noticeable hitch. Templates only change when the game loads more, so skip the
  // scan unless a lot of new objects showed up, or once a minute at most.
  static int lastCount = -1;
  static ULONGLONG lastScan = 0;
  if (templates) {
    int count = UE3::ObjectCount();
    bool have;
    {
      std::lock_guard lock(g_mutex);
      have = !g_templates.empty();
    }
    if (have && std::abs(count - lastCount) < 5000 && now - lastScan < 60000) {
      last = now;
      return;
    }
    lastCount = count;
    lastScan = now;
  }
  if (g_refreshQueued.exchange(true)) return;
  last = now;
  GameThread::Post([templates] {
    if (templates) RefreshTemplates();
    else RefreshGear();
    g_refreshQueued = false;
  });
}

// Sends an item's current values to the host, the same call the game uses after the forge.
void SendItem(Obj pc, Obj item, int index) {
  uint8_t info[248] = {};
  bool ok = false;
  Call(item, "GetNetInfo", {}, [&](Args& a) { ok = a.GetRaw("ReturnValue", info, sizeof info); });
  if (!ok) return;
  Call(pc, "ServerUpdateHeroEquipment", [&](Args& a) {
    a.Int("equipmentIndex", index);
    a.Raw("Info", info, sizeof info);
  });
}

void DrawSelected(const ItemInfo& item, float s) {
  ImDrawList* dl = ImGui::GetWindowDrawList();
  ImVec2 a = ImGui::GetCursorScreenPos();
  float icon = 64 * s;
  dl->AddRectFilled(a, a + ImVec2(icon, icon), IM_COL32(20, 14, 8, 220), 7 * s);
  ImTextureID tex = Icons::Get(item.texture);
  if (tex != ImTextureID_Invalid) dl->AddImage(tex, a + ImVec2(2, 2) * s, a + ImVec2(icon, icon) - ImVec2(2, 2) * s);
  dl->AddRect(a, a + ImVec2(icon, icon), IM_COL32(255, 211, 90, 220), 7 * s, 0, 1.5f * s);
  ImGui::SetCursorScreenPos(a + ImVec2(icon + 10 * s, 4 * s));
  ImGui::PushTextWrapPos(ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x - icon - 10 * s);
  ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(255, 243, 184, 255));
  ImGui::TextWrapped("%s", item.name.c_str());
  ImGui::PopStyleColor();
  ImGui::PopTextWrapPos();
  ImGui::SetCursorScreenPos(ImVec2(a.x, a.y + icon + 8 * s));
}

// ---------- Item editor panel ----------
Obj g_editObj = 0;
ItemInfo g_edit;  // the values being edited

void EditorPanel(float, float, float, float, float s) {
  WantFresh(false);
  std::vector<ItemInfo> gear;
  std::vector<std::string> names;
  {
    std::lock_guard lock(g_mutex);
    gear = g_gear;
    names = g_statNames;
  }
  Panels::Title("Item editor");
  if (gear.empty()) {
    Panels::Note("Your equipped gear shows here once your hero is loaded.");
    return;
  }
  Panels::BeginList("gear", g_editObj ? 170 : 420);
  for (auto& it : gear) {
    char id[32];
    snprintf(id, sizeof id, "%p", (void*)it.obj);
    if (Panels::Item(id, it.name.c_str(), it.sub.c_str(), it.obj == g_editObj, Icons::Get(it.texture))) {
      g_editObj = it.obj;
      g_edit = it;
    }
  }
  Panels::EndList();
  if (!g_editObj) {
    Panels::Note("Pick a piece of gear to change it.");
    return;
  }
  DrawSelected(g_edit, s);
  bool big = ImGui::GetIO().KeyShift;
  char buf[32];
  snprintf(buf, sizeof buf, "%d", g_edit.level);
  g_edit.level = std::max(1, g_edit.level + Panels::Stepper("lvl", "Level", buf) * (big ? 10 : 1));
  snprintf(buf, sizeof buf, "%d", g_edit.damage);
  g_edit.damage += Panels::Stepper("dmg", "Weapon damage", buf) * (big ? 100 : 10);
  ImGui::BeginChild("stats", ImVec2(0, 230 * s), ImGuiChildFlags_None, ImGuiWindowFlags_NoBackground);
  for (int i = 0; i < 11; ++i) {
    std::string label = i < (int)names.size() && !names[i].empty() ? names[i] : "Stat " + std::to_string(i + 1);
    snprintf(buf, sizeof buf, "%d", g_edit.stats[i]);
    g_edit.stats[i] += Panels::Stepper(("s" + std::to_string(i)).c_str(), label.c_str(), buf) * (big ? 100 : 10);
  }
  ImGui::Dummy(ImVec2(0, 0));
  ImGui::EndChild();
  if (Panels::Button("Apply", s)) {
    ItemInfo e = g_edit;
    GameThread::Post([e] {
      if (ObjectAt(Mem::Get<int32_t>(e.obj + Off::Index, -1)) != e.obj) return;  // the item is gone
      g_level.Set<int32_t>(e.obj, e.level);
      g_damage.Set<int32_t>(e.obj, e.damage);
      for (int i = 0; i < 11; ++i) Mem::Set<int32_t>(e.obj + g_stats.Offset() + i * 4, e.stats[i]);
      SendItem(GameThread::LocalController(), e.obj, e.index);
      Log::Info("Item editor: applied changes to %s", e.name.c_str());
      g_lastGear = 0;
    });
  }
  Panels::Note("Shift steps ten times as far. Changes are saved to your hero.");
}

// ---------- Item spawner panel ----------
char g_search[64] = {};
Obj g_spawnObj = 0;
std::string g_spawnNote;  // what the last press did, shown under the button for a few seconds
ULONGLONG g_spawnNoteAt = 0;

void SetSpawnNote(std::string text) {
  std::lock_guard lock(g_mutex);
  g_spawnNote = std::move(text);
  g_spawnNoteAt = GetTickCount64();
}

// Items go in one at a time, a little apart. The game's own GiveEquipmentToItemBox no longer
// checks whether the box is full, and spam clicking it stacked up dozens of items and HUD popups
// in a second, which nearly took the game down. So: one batch at a time, the full check first,
// and only the last item shows the game's popup.
constexpr int kMaxSpawn = 100;
constexpr ULONGLONG kSpawnGapMs = 100;
int g_spawnAmount = 1;
std::atomic<bool> g_pastFull{false};  // the player chose to keep going after the box is full
std::atomic<bool> g_spawning{false};

struct SpawnBatch {
  std::string name;
  uint8_t info[248] = {};
  int total = 0, made = 0;
  bool pastFull = false;
  ULONGLONG next = 0;
};

bool ItemBoxFull(Obj hero) {
  static Prop userId("DunDefHero", "UserID");
  Obj hm = Util::HeroManager();
  if (!hm || !hero) return false;
  bool full = false;
  Call(hm, "IsItemBoxFull", [&](Args& a) { a.Int("UserID", userId.Get<int32_t>(hero)); },
       [&](Args& a) { full = a.GetBool("ReturnValue"); });
  return full;
}

void SpawnNext(std::shared_ptr<SpawnBatch> b) {
  if (GetTickCount64() < b->next) {
    GameThread::Post([b] { SpawnNext(b); });
    return;
  }
  Obj pc = GameThread::LocalController();
  auto finish = [&](const std::string& text) {
    SetSpawnNote(text);
    Log::Info("Item spawner: %s", text.c_str());
    g_spawning = false;
  };
  if (!pc) return finish("Stopped: no player. Made " + std::to_string(b->made) + " " + b->name + ".");
  if (!b->pastFull && ItemBoxFull(Util::HeroOf(pc)))
    return finish("Your item box is full. Made " + std::to_string(b->made) + " of " + std::to_string(b->total) + " " + b->name + ".");
  bool last = b->made + 1 == b->total;
  Call(pc, "GiveEquipmentToItemBox", [&](Args& a) {
    a.Raw("theEquipmentInfo", b->info, sizeof b->info);
    a.Bool("bNotifyUser", last);
    a.Bool("bForceEquipmentIntoItemBox", true);
  });
  ++b->made;
  if (last) return finish(b->total == 1 ? b->name + " is in your item box." : std::to_string(b->total) + " " + b->name + " are in your item box.");
  SetSpawnNote("Making " + b->name + ": " + std::to_string(b->made) + " of " + std::to_string(b->total));
  b->next = GetTickCount64() + kSpawnGapMs;
  GameThread::Post([b] { SpawnNext(b); });
}

void SpawnerPanel(float, float, float, float, float s) {
  WantFresh(true);
  std::vector<ItemInfo> all;
  {
    std::lock_guard lock(g_mutex);
    all = g_templates;
  }
  Panels::Title("Item spawner");
  Panels::TextBox("##itemsearch", g_search, sizeof g_search, s);
  std::string needle = g_search;
  std::transform(needle.begin(), needle.end(), needle.begin(), [](unsigned char ch) { return (char)std::tolower(ch); });
  Panels::BeginList("templates", 380);
  const ItemInfo* chosen = nullptr;
  int shown = 0;
  for (auto& it : all) {
    std::string low = it.name;
    std::transform(low.begin(), low.end(), low.begin(), [](unsigned char ch) { return (char)std::tolower(ch); });
    if (!needle.empty() && low.find(needle) == std::string::npos) continue;
    if (++shown > 400) break;
    char id[32];
    snprintf(id, sizeof id, "%p", (void*)it.obj);
    if (Panels::Item(id, it.name.c_str(), it.sub.c_str(), it.obj == g_spawnObj, Icons::Get(it.texture))) g_spawnObj = it.obj;
    if (it.obj == g_spawnObj) chosen = &it;
  }
  Panels::EndList();
  if (all.empty()) Panels::Note("Looking through the game's items...");
  if (!chosen) {
    Panels::Note("Pick an item. Only items the game has loaded right now are listed, so the tavern shows the most.");
    return;
  }
  DrawSelected(*chosen, s);
  bool big = ImGui::GetIO().KeyShift;
  char buf[16];
  snprintf(buf, sizeof buf, "%d", g_spawnAmount);
  g_spawnAmount = std::clamp(g_spawnAmount + Panels::Stepper("amount", "How many", buf) * (big ? 10 : 1), 1, kMaxSpawn);
  bool pastFull = g_pastFull;
  if (Panels::Check("pastfull", "Keep going when the box is full", &pastFull)) g_pastFull = pastFull;
  bool busy = g_spawning.load();
  if (Panels::Button(busy ? "Making items..." : "Put in my item box", s) && !busy) {
    g_spawning = true;
    Obj tmpl = chosen->obj;
    std::string name = chosen->name;
    int amount = g_spawnAmount;
    bool pastFull = g_pastFull;
    GameThread::Post([tmpl, name, amount, pastFull] {
      auto batch = std::make_shared<SpawnBatch>();
      batch->name = name;
      batch->total = amount;
      batch->pastFull = pastFull;
      bool ok = false;
      Call(tmpl, "GetNetInfo", [](Args& a) { a.Bool("UseSelfAsTemplate", true); }, [&](Args& a) { ok = a.GetRaw("ReturnValue", batch->info, sizeof batch->info); });
      if (!ok) {
        SetSpawnNote("Couldn't make " + name + ". Try picking it again.");
        g_spawning = false;
        return;
      }
      SpawnNext(batch);
    });
  }
  std::string note;
  {
    std::lock_guard lock(g_mutex);
    if (GetTickCount64() - g_spawnNoteAt < 5000) note = g_spawnNote;
  }
  if (!note.empty()) Panels::Note(note.c_str());
}

// ---------- Rename items panel ----------
Obj g_renameObj = 0;
char g_itemName[128] = {};

void RenameItemsPanel(float, float, float, float, float s) {
  WantFresh(false);
  std::vector<ItemInfo> gear;
  {
    std::lock_guard lock(g_mutex);
    gear = g_gear;
  }
  Panels::Title("Rename items");
  Panels::BeginList("gear", 300);
  const ItemInfo* chosen = nullptr;
  for (auto& it : gear) {
    char id[32];
    snprintf(id, sizeof id, "%p", (void*)it.obj);
    if (Panels::Item(id, it.name.c_str(), it.sub.c_str(), it.obj == g_renameObj, Icons::Get(it.texture))) g_renameObj = it.obj;
    if (it.obj == g_renameObj) chosen = &it;
  }
  Panels::EndList();
  if (!chosen) {
    Panels::Note(gear.empty() ? "Your equipped gear shows here once your hero is loaded." : "Pick a piece of gear, then type its new name.");
    return;
  }
  Panels::TextBox("##itemname", g_itemName, sizeof g_itemName, s);
  if (Panels::Button("Apply", s) && g_itemName[0]) {
    Obj item = chosen->obj;
    int index = chosen->index;
    std::wstring name = Util::Widen(g_itemName);
    GameThread::Post([item, index, name] {
      Obj pc = GameThread::LocalController();
      // Our own copy: put the name into the item's net info and let the item copy it in, so the
      // game owns the text. Then tell the host.
      static Obj netInfo = Find("EquipmentNetInfo", "ScriptStruct");
      Obj nameProp = netInfo ? Layout::FindProperty(netInfo, "UserEquipmentName") : 0;
      uint8_t info[248] = {};
      bool ok = false;
      Call(item, "GetNetInfo", {}, [&](Args& a) { ok = a.GetRaw("ReturnValue", info, sizeof info); });
      if (ok && nameProp) {
        int off = Mem::Get<int32_t>(nameProp + Layout::Get().offset);
        struct { const wchar_t* data; int32_t num, max; } str{name.c_str(), (int32_t)name.size() + 1, (int32_t)name.size() + 1};
        if (off >= 0 && off + 12 <= 248) {
          std::memcpy(info + off, &str, 12);
          Call(item, "InitFromNetInfo", [&](Args& a) { a.Raw("Info", info, sizeof info); });
        }
      }
      Call(pc, "ServerUpdateEquipmentName", [&](Args& a) {
        a.Int("equipmentIndex", index);
        a.Str("EquipmentName", name);
        a.Str("creatorName", L"");
        a.Bool("bIsVerified", true);
      });
      Log::Info("Rename items: renamed gear slot %d", index);
      g_lastGear = 0;
    });
  }
}

// ---------- Max armor resistances ----------
// Each piece of armor has four resistance slots, a damage type and a percent each. The hero's
// resistance to a type is the sum over the armor worn, capped by the game at 90%. This fills
// every armor slot (adding the basic types an item is missing) so each type reaches the cap,
// then sends each piece to the host the same way the item editor does.
const char* MaxResistances(const Ctx& c, Obj pc, const Want& w) {
  static Prop reductions("HeroEquipmentNative", "DamageReductions");
  static const char* kTypes[] = {"DunDefDamageType_Generic", "DunDefDamageType_Poison", "DunDefDamageType_Fire", "DunDefDamageType_Lightning"};
  if (!w.pressed) return nullptr;
  Obj hero = Util::HeroOf(pc);
  if (!hero) return "No hero loaded";
  if (!reductions.Ok()) return "The game's resistance info was not found";
  Obj types[4];
  for (int i = 0; i < 4; ++i)
    if (!(types[i] = Find(kTypes[i], "Class"))) return "The game's damage types were not found";

  // Armor is the gear that has any resistance slot in use. Weapons and pets have none.
  struct Piece { Obj item; int index; };
  std::vector<Piece> armor;
  auto items = Util::ObjArray(hero, g_heroGear.Offset());
  for (int i = 0; i < (int)items.size(); ++i) {
    if (!items[i]) continue;
    bool any = false;
    for (int s = 0; s < 4; ++s) any |= Mem::Get<uint32_t>(items[i] + reductions.Offset() + s * 8) != 0;
    if (any) armor.push_back({items[i], i});
  }
  if (armor.empty()) return "You aren't wearing any armor";

  // Some modes lower resistances (nightmare does), so aim for whatever reaches the cap there.
  float mult = 1;
  if (c.gri) Call(c.gri, "GetPlayerDamageResistanceMultiplier", {}, [&](Args& a) { mult = a.GetFloat("ReturnValue", 1); });
  int need = (int)std::ceil(90.0f / std::max(mult, 0.05f));
  int each = std::min(99, (need + (int)armor.size() - 1) / (int)armor.size());

  BackUpSaves();
  for (auto& p : armor) {
    uintptr_t base = p.item + reductions.Offset();
    for (int t = 0; t < 4; ++t) {
      // Use the slot that already has this type, or else the first empty one.
      int slot = -1;
      for (int s = 0; s < 4 && slot < 0; ++s)
        if (Mem::Get<uint32_t>(base + s * 8) == types[t]) slot = s;
      for (int s = 0; s < 4 && slot < 0; ++s)
        if (Mem::Get<uint32_t>(base + s * 8) == 0) slot = s;
      if (slot < 0) continue;
      Mem::Set<uint32_t>(base + slot * 8, (uint32_t)types[t]);
      Mem::Set<int32_t>(base + slot * 8 + 4, each);
    }
    SendItem(pc, p.item, p.index);
  }
  g_lastGear = 0;
  Log::Info("Max armor resistances: %d pieces set to %d%% each", (int)armor.size(), each);
  return nullptr;
}

}  // namespace

void RegisterLoot() {
  Add("Pull in mana", &PullMana);

  Def drop;
  drop.name = "Drop mana";
  drop.run = &DropMana;
  drop.oneShot = true;
  drop.min = 100, drop.max = 1000000, drop.step = 100, drop.def = 1000;
  Add(drop);

  Def shop;
  shop.name = "Free shopping";
  shop.run = &Idle;
  shop.install = [] { ScriptHook::Watch("DunDefPlayerController", "RemoveBankedMana", &OnRemoveBankedMana); };
  Add(shop);
  Def craft;
  craft.name = "Free crafting";
  craft.run = &Idle;
  craft.install = [] {
    ScriptHook::WatchAll("UI_EquipmentInfo_New", "GetVoidShardAmount", &OnCrystalCount);
    ScriptHook::WatchAll("UI_EquipmentInfo_New", "ConsumeItems", &OnConsumeCrystals);
  };
  Add(craft);
  Add("Trade gifts", &Idle);

  Def editor;
  editor.name = "Item editor";
  editor.run = &Idle;
  editor.panel = &EditorPanel;
  Add(editor);

  Add("Max armor resistances", &MaxResistances);

  Def spawner;
  spawner.name = "Item spawner";
  spawner.run = &Idle;
  spawner.panel = &SpawnerPanel;
  Add(spawner);

  Def rename;
  rename.name = "Rename items";
  rename.run = &Idle;
  rename.panel = &RenameItemsPanel;
  Add(rename);
  // "Item stat viewer" is drawn by the ESP tab with the rest of the loot marks.
}

}  // namespace Feat
