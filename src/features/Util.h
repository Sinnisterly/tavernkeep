#pragma once
#include <windows.h>

#include <string>
#include <vector>

#include "features/Scene.h"
#include "ue3/Core.h"

// Small helpers shared by the tab files. Game thread only unless a comment says otherwise.
namespace Feat::Util {

using UE3::Obj;

// The objects in an array property at obj + offset (an array is { data, count, capacity }).
std::vector<Obj> ObjArray(Obj obj, int offset);
int ArrayCount(Obj obj, int offset);

// Reads a text property at obj + offset.
std::wstring ReadStr(Obj obj, int offset);

std::string Narrow(const std::wstring& w);
std::wstring Widen(const std::string& s);

// A property on whatever class the object is, found once per class. -1 if it has none.
int OffsetOn(Obj obj, const char* propName);

// The game's own display name for an actor or template when it has one, otherwise its class name
// tidied up ("DunDefEnemy_GoblinCopter" becomes "Goblin Copter").
std::string Readable(Obj obj);

Scene::Vec Location(Obj actor);
float Distance(const Scene::Vec& a, const Scene::Vec& b);

// The camera the local player is seeing through right now.
Scene::View CameraView(Obj pc);

// True at most once every ms milliseconds for this timer.
bool Every(ULONGLONG& last, ULONGLONG ms);

// True if this actor is on the players' side (heroes, towers, summoned minions).
bool IsFriendly(Obj actor);

// Our hero data object (DunDefHero) through the controller's own GetHero.
Obj HeroOf(Obj pc);

// The game's DunDefHeroManager: saves, progress, unlocks and the full hero list. 0 if not up yet.
Obj HeroManager();

// Abilities the controller has right now (build, upgrade, hero skills).
std::vector<Obj> Abilities(Obj pc);
// The first ability of a class (or subclass), or 0.
Obj AbilityOf(Obj pc, const char* className);

// The point the camera is looking at, traced from the view. false if it hits nothing near.
bool AimPoint(Obj pc, Scene::Vec& out);

}  // namespace Feat::Util
