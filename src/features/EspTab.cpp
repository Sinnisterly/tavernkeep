// ESP tab. Builds the marks for enemies, loot, players and towers. How they look (boxes, lines,
// distance limit) is read by Scene::Draw straight from these rows.
#include <map>
#include <string>

#include "features/Feature.h"
#include "features/Scene.h"
#include "features/Util.h"
#include "ue3/Call.h"
#include "ue3/GameThread.h"
#include "ue3/Mem.h"
#include "ue3/Prop.h"
#include "ue3/World.h"

namespace Feat {

std::vector<UE3::Obj> HostileEnemies();

namespace {

using namespace UE3;
using Util::Every;

Prop g_health("Pawn", "Health"), g_healthMax("Pawn", "HealthMax");
Prop g_cylinder("Pawn", "CylinderComponent");
Prop g_cylHeight("CylinderComponent", "CollisionHeight"), g_cylRadius("CylinderComponent", "CollisionRadius");
Prop g_targetHealth("DunDefDamageableTarget", "Health"), g_targetMax("DunDefDamageableTarget", "MaxHealth");

bool On(const char* row) {
  Live* l = FindLive(row);
  return l && l->on.load();
}

// Feet position and size from the actor's collision cylinder (Location is its middle).
void Shape(Obj actor, Scene::Mark& m, float fallbackHeight) {
  Obj cyl = g_cylinder.Get<Obj>(actor);
  float h = cyl ? g_cylHeight.Get<float>(cyl) : 0, r = cyl ? g_cylRadius.Get<float>(cyl) : 0;
  if (h <= 0) h = fallbackHeight / 2;
  if (r <= 0) r = h * 0.5f;
  m.pos = Util::Location(actor);
  m.pos.z -= h;
  m.height = h * 2;
  m.radius = r;
}

std::string HealthText(int hp, int max) { return std::to_string(hp) + " / " + std::to_string(max); }

// Line of sight is a trace per enemy, so it's checked a few times a second, not every frame.
std::map<Obj, bool> g_sight;
ULONGLONG g_lastSight = 0;

const char* Enemies(const Ctx& c, Obj pc, const Want&) {
  if (!On("Show enemies") && !On("Enemy labels")) return nullptr;
  bool sightCheck = On("Only when in sight") && Every(g_lastSight, 250);
  if (sightCheck) g_sight.clear();
  for (Obj e : HostileEnemies()) {
    Scene::Mark m;
    m.kind = Scene::Kind::Enemy;
    Shape(e, m, 100);
    int hp = g_health.Get<int32_t>(e), max = g_healthMax.Get<int32_t>(e);
    m.health = max > 0 ? (float)hp / max : -1;
    m.label = Util::Readable(e);
    m.sub = HealthText(hp, max);
    std::string cls = NameOf(ClassOf(e));
    m.boss = cls.find("Boss") != std::string::npos || cls.find("Ogre") != std::string::npos;
    if (sightCheck) {
      bool seen = true;
      Call(pc, "LineOfSightTo", [&](Args& a) { a.Object("Other", e); }, [&](Args& a) { seen = a.GetBool("ReturnValue"); });
      g_sight[e] = seen;
    }
    auto it = g_sight.find(e);
    m.inSight = it == g_sight.end() || it->second;
    Scene::Add(m);
  }
  return nullptr;
}

// A short list of an item's biggest stats, for the stat viewer.
std::string StatLine(Obj item) {
  static Prop stats("HeroEquipmentNative", "StatModifiers"), level("HeroEquipmentNative", "Level");
  static const char* shortNames[11] = {"HP", "Spd", "Dmg", "Cast", "Ab1", "Ab2", "THP", "TRate", "TDmg", "TRng", "Extra"};
  std::string out = "Lv " + std::to_string(level.Get<int32_t>(item));
  for (int i = 0; i < 11; ++i) {
    int v = Mem::Get<int32_t>(item + stats.Offset() + i * 4);
    if (v) out += "  " + std::string(shortNames[i]) + " " + std::to_string(v);
  }
  return out;
}

const char* Loot(const Ctx&, Obj, const Want&) {
  static Prop equipObj("DunDefDroppedEquipment", "MyEquipmentObject");
  bool show = On("Loot"), stats = On("Item stat viewer");
  if (!show && !stats) return nullptr;
  for (Obj d : World::All("DunDefDroppedEquipment")) {
    Obj item = equipObj.Get<Obj>(d);
    Scene::Mark m;
    m.kind = Scene::Kind::Loot;
    m.pos = Util::Location(d);
    m.height = 40;
    m.radius = 20;
    m.col = IM_COL32(134, 255, 92, 255);
    std::wstring full;
    if (item) Call(item, "GetFullEquipmentName", {}, [&](Args& a) { full = a.GetStr("ReturnValue"); });
    m.label = full.empty() ? Util::Readable(item ? item : d) : Util::Narrow(full);
    if (stats && item) m.sub = StatLine(item);
    Scene::Add(m);
  }
  return nullptr;
}

const char* Players(const Ctx& c, Obj, const Want& w) {
  static Prop pri("Pawn", "PlayerReplicationInfo"), name("PlayerReplicationInfo", "PlayerName");
  if (!w.on) return nullptr;
  for (Obj p : World::All("DunDefPlayer")) {
    if (p == c.pawn) continue;
    Scene::Mark m;
    m.kind = Scene::Kind::Player;
    Shape(p, m, 100);
    int hp = g_health.Get<int32_t>(p), max = g_healthMax.Get<int32_t>(p);
    m.health = max > 0 ? (float)hp / max : -1;
    m.label = Util::Narrow(Util::ReadStr(pri.Get<Obj>(p), name.Offset()));
    m.sub = HealthText(hp, max);
    m.col = IM_COL32(134, 242, 255, 255);
    Scene::Add(m);
  }
  return nullptr;
}

const char* Towers(const Ctx&, Obj, const Want& w) {
  if (!w.on) return nullptr;
  for (Obj t : World::All("DunDefTower")) {
    Scene::Mark m;
    m.kind = Scene::Kind::Tower;
    m.pos = Util::Location(t);
    m.height = 80;
    m.radius = 30;
    int hp = g_targetHealth.Get<int32_t>(t), max = g_targetMax.Get<int32_t>(t);
    m.health = max > 0 ? (float)hp / max : -1;
    m.label = Util::Readable(t);
    m.sub = HealthText(hp, max);
    m.col = IM_COL32(120, 180, 255, 255);
    Scene::Add(m);
  }
  return nullptr;
}

const char* Idle(const Ctx&, Obj, const Want&) { return nullptr; }

}  // namespace

void RegisterEsp() {
  Add("Show enemies", &Enemies);
  Add("Enemy labels", &Idle);  // drawn from the same enemy list

  Def boxes;
  boxes.name = "Boxes";
  boxes.run = &Idle;
  boxes.labels = {"Off", "Box", "Corners", "3D"};
  boxes.def = 2;
  Add(boxes);
  Add("Health bars", &Idle);
  Add("Name and level", &Idle);
  Add("Distance", &Idle);

  Def lines;
  lines.name = "Lines";
  lines.run = &Idle;
  lines.labels = {"Off", "Bottom", "Middle"};
  lines.def = 1;
  Add(lines);
  Add("Off-screen arrows", &Idle);

  Def dist;
  dist.name = "Max distance";
  dist.run = &Idle;
  dist.min = 0, dist.max = 500, dist.step = 10, dist.def = 60;
  dist.fmt = "%.0f m";
  Add(dist);
  Add("Only when in sight", &Idle);
  Add("Always show bosses", &Idle);

  Add("Loot", &Loot);
  Add("Item stat viewer", &Idle);  // adds stats to the loot marks above
  Add("Players", &Players);
  Add("Towers", &Towers);
}

}  // namespace Feat
