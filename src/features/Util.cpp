#include "features/Util.h"

#include <cmath>
#include <cstring>
#include <map>
#include <unordered_map>

#include "ue3/Call.h"
#include "ue3/GameThread.h"
#include "ue3/Layout.h"
#include "ue3/Mem.h"
#include "ue3/Prop.h"
#include "ue3/World.h"

namespace Feat::Util {

struct RawArray {
  uint32_t data;
  int32_t num, max;
};

std::vector<Obj> ObjArray(Obj obj, int offset) {
  std::vector<Obj> out;
  RawArray a{};
  if (!obj || offset < 0 || !Mem::Read(obj + offset, a) || a.num <= 0 || a.num > 4096 || !a.data) return out;
  out.resize(a.num);
  std::vector<uint32_t> raw(a.num);
  if (!Mem::Read(a.data, raw.data(), a.num * 4)) return {};
  for (int i = 0; i < a.num; ++i) out[i] = raw[i];
  return out;
}

int ArrayCount(Obj obj, int offset) {
  RawArray a{};
  if (!obj || offset < 0 || !Mem::Read(obj + offset, a) || a.num < 0 || a.num > 100000) return 0;
  return a.num;
}

std::wstring ReadStr(Obj obj, int offset) {
  RawArray s{};
  if (!obj || offset < 0 || !Mem::Read(obj + offset, s) || !s.data || s.num <= 1 || s.num > 4096) return {};
  std::wstring out(s.num - 1, L'\0');
  if (!Mem::Read(s.data, out.data(), (s.num - 1) * sizeof(wchar_t))) return {};
  return out;
}

std::string Narrow(const std::wstring& w) {
  if (w.empty()) return {};
  int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
  std::string out(n, '\0');
  WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), out.data(), n, nullptr, nullptr);
  return out;
}

std::wstring Widen(const std::string& s) {
  if (s.empty()) return {};
  int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
  std::wstring out(n, L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), out.data(), n);
  return out;
}

int OffsetOn(Obj obj, const char* propName) {
  static std::map<std::pair<Obj, std::string>, int> cache;
  if (!obj) return -1;
  Obj cls = UE3::ClassOf(obj);
  auto key = std::make_pair(cls, std::string(propName));
  auto it = cache.find(key);
  if (it != cache.end()) return it->second;
  Obj p = UE3::Layout::FindProperty(cls, propName);
  int off = p ? Mem::Get<int32_t>(p + UE3::Layout::Get().offset) : -1;
  cache[key] = off;
  return off;
}

std::string Readable(Obj obj) {
  if (!obj) return {};
  for (const char* prop : {"DescriptiveName", "UserEquipmentName", "EquipmentName"}) {
    std::string s = Narrow(ReadStr(obj, OffsetOn(obj, prop)));
    if (!s.empty()) return s;
  }
  // Class name without the game's prefixes, with spaces before capitals.
  std::string n = UE3::NameOf(UE3::ClassOf(obj));
  for (const char* prefix : {"DunDefEnemy_", "DunDefTower_", "DunDef", "HeroEquipment_"})
    if (n.rfind(prefix, 0) == 0 && n.size() > strlen(prefix)) { n = n.substr(strlen(prefix)); break; }
  std::string out;
  for (size_t i = 0; i < n.size(); ++i) {
    char c = n[i];
    if (c == '_') { out += ' '; continue; }
    if (i > 0 && isupper((unsigned char)c) && islower((unsigned char)n[i - 1])) out += ' ';
    out += c;
  }
  return out;
}

Scene::Vec Location(Obj actor) {
  static UE3::Prop loc("Actor", "Location");
  return loc.Get<Scene::Vec>(actor);
}

float Distance(const Scene::Vec& a, const Scene::Vec& b) {
  float dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
  return std::sqrt(dx * dx + dy * dy + dz * dz);
}

Scene::View CameraView(Obj pc) {
  static UE3::Prop camera("PlayerController", "PlayerCamera");
  static UE3::Prop cache("Camera", "CameraCache");
  Scene::View v;
  Obj cam = camera.Get<Obj>(pc);
  if (!cam || !cache.Ok()) return v;
  // CameraCache is { float TimeStamp; POV { Location; Rotation; FOV } }.
  struct Pov {
    float x, y, z;
    int pitch, yaw, roll;
    float fov;
  } pov{};
  if (!Mem::Read(cam + cache.Offset() + 4, pov)) return v;
  v.loc = {pov.x, pov.y, pov.z};
  v.pitch = pov.pitch;
  v.yaw = pov.yaw;
  v.roll = pov.roll;
  v.fov = pov.fov > 1 ? pov.fov : 90;
  return v;
}

bool Every(ULONGLONG& last, ULONGLONG ms) {
  ULONGLONG now = GetTickCount64();
  if (now - last < ms) return false;
  last = now;
  return true;
}

bool IsFriendly(Obj actor) {
  static UE3::Prop pcTeam("DunDefPlayerController", "TargetingTeam");
  Obj me = UE3::GameThread::LocalController();
  int off = OffsetOn(actor, "TargetingTeam");
  if (!me || off < 0) return false;
  return Mem::Get<int32_t>(actor + off) == pcTeam.Get<int32_t>(me);
}

Obj HeroOf(Obj pc) {
  Obj hero = 0;
  UE3::Call(pc, "GetHero", {}, [&](UE3::Args& a) { hero = a.GetObj("ReturnValue"); });
  return hero;
}

std::vector<Obj> Abilities(Obj pc) {
  static UE3::Prop abilities("DunDefPlayerController", "PlayerAbilities");
  return abilities.Ok() ? ObjArray(pc, abilities.Offset()) : std::vector<Obj>{};
}

Obj AbilityOf(Obj pc, const char* className) {
  Obj cls = UE3::Find(className, "Class");
  if (!cls) return 0;
  for (Obj a : Abilities(pc))
    if (UE3::World::IsA(a, cls)) return a;
  return 0;
}

bool AimPoint(Obj pc, Scene::Vec& out) {
  static UE3::Prop pawnProp("Controller", "Pawn");
  Obj pawn = pawnProp.Get<Obj>(pc);
  Obj tracer = pawn ? pawn : pc;
  Scene::View v = CameraView(pc);
  const float k = 3.14159265f * 2 / 65536.0f;
  float p = v.pitch * k, y = v.yaw * k;
  Scene::Vec dir{std::cos(p) * std::cos(y), std::cos(p) * std::sin(y), std::sin(p)};
  Scene::Vec end{v.loc.x + dir.x * 20000, v.loc.y + dir.y * 20000, v.loc.z + dir.z * 20000};
  bool hit = false;
  UE3::Call(
      tracer, "Trace",
      [&](UE3::Args& a) {
        a.Raw("TraceEnd", &end, 12);
        a.Raw("TraceStart", &v.loc, 12);
        a.Bool("bTraceActors", false);
      },
      [&](UE3::Args& a) {
        Scene::Vec loc{};
        if (a.GetRaw("HitLocation", &loc, 12) && (loc.x || loc.y || loc.z)) {
          out = loc;
          hit = true;
        }
      });
  return hit;
}

Obj HeroManager() {
  // GetHeroManager is static, so the class's default object can run it.
  static Obj cdo = UE3::Find("Default__DunDefHeroManager", "DunDefHeroManager");
  Obj out = 0;
  if (cdo) UE3::Call(cdo, "GetHeroManager", {}, [&](UE3::Args& a) { out = a.GetObj("ReturnValue"); });
  return out;
}

}  // namespace Feat::Util
