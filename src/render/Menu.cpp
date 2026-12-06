#include "render/Menu.h"
#include "render/Overlay.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <mutex>
#include <string>
#include <vector>

#include <imgui.h>

#include "Brand.h"
#include "core/Config.h"
#include "core/Log.h"
#include "features/Feature.h"
#include "features/Panels.h"
#include "render/Features.h"
#include "render/Skin.h"
#include "ue3/Call.h"
#include "ue3/Game.h"
#include "ue3/GameThread.h"

namespace Menu {
namespace {


using Skin::Col::Cream;
using Skin::Col::Cyan;
using Skin::Col::White;

enum class Page { Tab, Hotkeys };

int g_tab = 0;
Page g_page = Page::Tab;
char g_search[64] = {};
// Which hotkey the next key press sets: 0 none, then the menu key, the ally key and the spawn key.
enum class KeyFor { None, Menu, Ally, Spawn };
std::atomic<KeyFor> g_waitingKey{KeyFor::None};
std::atomic<const char*> g_shownTab{nullptr};
std::string g_detailName = "Tavernkeep", g_detailWhat = "Point at a row to see what it does.", g_detailGuest = "Each row also says how it works when you are a guest.";

std::string KeyName(int vk) {
  UINT sc = MapVirtualKeyW((UINT)vk, MAPVK_VK_TO_VSC);
  LONG lp = (LONG)(sc << 16);
  switch (vk) {
    case VK_LEFT: case VK_RIGHT: case VK_UP: case VK_DOWN: case VK_PRIOR: case VK_NEXT:
    case VK_END: case VK_HOME: case VK_INSERT: case VK_DELETE: case VK_DIVIDE: case VK_NUMLOCK:
      lp |= 1 << 24;
  }
  wchar_t buf[64] = {};
  if (GetKeyNameTextW(lp, buf, 64) > 0) {
    char out[128] = {};
    WideCharToMultiByte(CP_UTF8, 0, buf, -1, out, sizeof out, nullptr, nullptr);
    return out;
  }
  char out[32];
  snprintf(out, sizeof out, "Key 0x%X", vk);
  return out;
}

bool Contains(const char* hay, const char* needle) {
  std::string h(hay), n(needle);
  std::transform(h.begin(), h.end(), h.begin(), [](unsigned char c) { return (char)std::tolower(c); });
  std::transform(n.begin(), n.end(), n.begin(), [](unsigned char c) { return (char)std::tolower(c); });
  return h.find(n) != std::string::npos;
}

// ---------- Rows ----------

struct RowView {
  const char* name = "";
  Features::Kind kind = Features::Kind::Toggle;
  const char* tile = "gry";
  const char* icon = "i-star";
  bool hasBadge = true;
  Skin::Badge badge = Skin::Badge::Local;
  const char* what = "";
  const char* guest = "";
  std::string value;
  const char* why = nullptr;  // greyed out with this reason
  bool on = false;
};

struct RowInput {
  bool clicked = false, left = false, right = false;
};

RowInput DrawRow(ImDrawList* dl, const RowView& r, float x0, float x1, float s) {
  RowInput in;
  ImVec2 a = ImGui::GetCursorScreenPos();
  a.x = x0;
  float h = 50 * s;
  ImVec2 b(x1, a.y + h);
  ImGui::SetCursorScreenPos(a);
  ImGui::PushID(r.name);
  // A greyed row can still be switched off, so nothing gets stuck on. The arrows sit on top of the
  // row, so the row has to let them take the click.
  ImGui::SetNextItemAllowOverlap();
  in.clicked = ImGui::InvisibleButton("row", ImVec2(x1 - x0, h)) && (!r.why || r.on);
  bool hovered = ImGui::IsItemHovered();
  if (hovered) {
    dl->AddRectFilled(a, b, IM_COL32(255, 245, 210, 51), 9 * s);
    dl->AddRect(a, b, IM_COL32(80, 60, 30, 90), 9 * s, 0, 1 * s);
    g_detailName = r.name;
    g_detailWhat = r.what;
    g_detailGuest = r.why ? std::string(r.why) + ". " + r.guest : r.guest;
  }
  bool greyed = r.why != nullptr;
  float my = a.y + h / 2;
  Skin::Tile(dl, ImVec2(a.x + 10 * s, my - 22 * s), 44, r.tile, r.icon, r.on, greyed, s);
  float nx = a.x + 66 * s;
  if (r.kind != Features::Kind::Info) {
    Skin::OButton(dl, ImVec2(nx + 14 * s, my), 28, r.on && !greyed, s);
    nx += 40 * s;
  }
  ImFont* f = Skin::BodyFont();
  ImU32 nameCol = greyed ? IM_COL32(217, 210, 194, 255) : White;
  if (greyed) {
    float nh = Skin::TextSize(f, 21, r.name, s).y, wh = Skin::TextSize(f, 14, r.why, s).y;
    float top = my - (nh + wh) / 2;
    Skin::Text(dl, f, 21, ImVec2(nx, top), nameCol, r.name, s);
    dl->AddText(f, Skin::BodyPx(14, s), ImVec2(nx, top + nh), Skin::Col::WhyText, r.why);
  } else {
    Skin::Text(dl, f, 21, ImVec2(nx, my - Skin::TextSize(f, 21, r.name, s).y / 2), nameCol, r.name, s);
  }

  float right = b.x - 10 * s;
  if (r.hasBadge) right -= Skin::DrawBadge(dl, ImVec2(right, my), r.badge, s) + 12 * s;
  if (!r.value.empty()) {
    float pw = std::max(92 * s, Skin::TextSize(f, 18, r.value.c_str(), s).x + 24 * s);
    bool arrows = r.kind == Features::Kind::Slider;
    float arrowW = arrows ? 24 * s : 0;
    ImVec2 pb(right - arrowW, my + 15 * s), pa(pb.x - pw, my - 15 * s);
    Skin::Plate(dl, pa, pb, s);
    ImVec2 ts = Skin::TextSize(f, 18, r.value.c_str(), s);
    Skin::Text(dl, f, 18, ImVec2((pa.x + pb.x - ts.x) / 2, my - ts.y / 2), White, r.value.c_str(), s);
    if (arrows) {
      ImVec2 lc(pa.x - 15 * s, my), rc(pb.x + 15 * s, my);
      Skin::Arrow(dl, lc, true, s);
      Skin::Arrow(dl, rc, false, s);
      if (!greyed) {
        ImGui::SetCursorScreenPos(lc - ImVec2(12, 14) * s);
        in.left = ImGui::InvisibleButton("left", ImVec2(24, 28) * s);
        ImGui::SetCursorScreenPos(rc - ImVec2(12, 14) * s);
        in.right = ImGui::InvisibleButton("right", ImVec2(24, 28) * s);
        if (in.left || in.right) in.clicked = false;
      }
    }
  }
  ImGui::PopID();
  ImGui::SetCursorScreenPos(ImVec2(x0, b.y + 6 * s));
  return in;
}

RowView FromFeature(const Features::Row& f) {
  RowView v;
  v.name = f.name;
  v.kind = f.kind;
  v.tile = f.tile;
  v.icon = f.icon;
  v.badge = f.badge;
  v.what = f.what;
  v.guest = f.guest;
  if (f.value) v.value = f.value;
  v.why = "Not built yet";
  if (Feat::Live* l = Feat::FindLive(f.name)) {
    v.why = l->why.load();
    v.on = l->on.load();
    v.badge = Feat::BadgeNow(f.name, f.badge);
    if (f.kind == Features::Kind::Slider) v.value = Feat::ValueText(f.name);
  }
  return v;
}

// Draws a feature row and passes clicks to its feature. Clicking a toggle or slider row turns it
// on or off. The arrows change a slider's value (Shift for ten steps). Buttons count a press.
void FeatureRow(ImDrawList* dl, const Features::Row& row, float x0, float x1, float s) {
  RowInput in = DrawRow(dl, FromFeature(row), x0, x1, s);
  Feat::Live* l = Feat::FindLive(row.name);
  if (!l) return;
  bool big = ImGui::GetIO().KeyShift;
  if (in.left) Feat::Step(row.name, -1, big);
  if (in.right) Feat::Step(row.name, +1, big);
  if (!in.clicked) return;
  const Feat::Def* d = Feat::FindDef(row.name);
  if (d && d->panel) Feat::SetOpenPanel(Feat::OpenPanel() == d->name ? nullptr : d->name);
  else if (row.kind == Features::Kind::Button) l->presses++;
  else l->on = !l->on.load();
}

void SectionStart(ImDrawList* dl, const char* label, bool first, float x0, float x1, float s) {
  ImVec2 p = ImGui::GetCursorScreenPos();
  if (!first) {
    dl->AddRectFilled(ImVec2(x0, p.y), ImVec2(x1, p.y + 3 * s), IM_COL32(46, 36, 20, 140));
    dl->AddLine(ImVec2(x0, p.y + 3.5f * s), ImVec2(x1, p.y + 3.5f * s), IM_COL32(255, 240, 200, 64), 1 * s);
  }
  p.y += 7 * s;
  Skin::Label(dl, ImVec2(x0, p.y + 9 * s), label, s);
  ImGui::SetCursorScreenPos(ImVec2(x0, p.y));
}

// ---------- Pages ----------

void DrawFeatureSections(ImDrawList* dl, const std::vector<Features::Section>& sections, float x0, float x1, float s) {
  bool first = true;
  for (auto& sec : sections) {
    SectionStart(dl, sec.label, first, x0, x1, s);
    first = false;
    for (auto& row : sec.rows) FeatureRow(dl, row, x0 + 116 * s, x1, s);
    ImGui::SetCursorScreenPos(ImGui::GetCursorScreenPos() + ImVec2(0, 5 * s));
  }
}

const char* RoleText(UE3::Game::Role r) {
  switch (r) {
    case UE3::Game::Role::Solo: return "Solo game";
    case UE3::Game::Role::Host: return "Hosting";
    case UE3::Game::Role::Guest: return "Playing as a guest";
    default: return "Not in a game yet";
  }
}

void DrawHome(ImDrawList* dl, float x0, float x1, float s) {
  SectionStart(dl, "Game", true, x0, x1, s);
  RowView v;
  v.kind = Features::Kind::Info;
  v.hasBadge = false;
  v.name = "You are";
  v.tile = "gld";
  v.icon = "i-home";
  v.value = RoleText(UE3::Game::CurrentRole());
  v.what = "Whether you are playing solo, hosting, or a guest in someone's game.";
  v.guest = "Some rows work differently as a guest. Each one says how.";
  DrawRow(dl, v, x0 + 116 * s, x1, s);
  v.name = "Map";
  v.icon = "i-world";
  v.tile = "gry";
  std::string map = UE3::Game::MapName();
  v.value = map.empty() ? "-" : map;
  v.what = "The map that is loaded right now.";
  v.guest = "";
  DrawRow(dl, v, x0 + 116 * s, x1, s);

  // Whether our code is running on the game thread yet. Features that change the game need it.
  bool linked = UE3::GameThread::Running();
  v.name = "Game link";
  v.icon = "i-star";
  v.tile = linked ? "grn" : "gry";
  v.value = linked ? "Ready" : "Waiting";
  v.what = "Whether Tavernkeep is hooked into the game. Features that change the game wait for this.";
  v.guest = "Goes to Ready once your hero is in a map or the tavern.";
  DrawRow(dl, v, x0 + 116 * s, x1, s);

  SectionStart(dl, "Menu", false, x0, x1, s);
  v.name = "Menu key";
  v.icon = "i-text";
  v.value = KeyName(Config::Get().menuKey) + " or Back + RB";
  v.what = "Opens and closes this menu. Change it on the Hotkeys page.";
  DrawRow(dl, v, x0 + 116 * s, x1, s);
  v.name = "Version";
  v.icon = "i-star";
  v.value = Brand::Version;
  v.what = "The Tavernkeep version you are running.";
  DrawRow(dl, v, x0 + 116 * s, x1, s);
}

void DrawHotkeys(ImDrawList* dl, float x0, float x1, float s) {
  auto& cfg = Config::Get();
  SectionStart(dl, "Menu", true, x0, x1, s);
  RowView v;
  v.hasBadge = false;
  v.kind = Features::Kind::Button;
  v.name = "Open the menu";
  v.tile = "gld";
  v.icon = "i-text";
  v.value = g_waitingKey == KeyFor::Menu ? "Press a key..." : KeyName(cfg.menuKey);
  v.what = "Click, then press the key you want. Esc cancels.";
  v.guest = "F1 is the game's console, so it is best left alone.";
  if (DrawRow(dl, v, x0 + 116 * s, x1, s).clicked) g_waitingKey = KeyFor::Menu;

  v.kind = Features::Kind::Info;
  v.name = "Pad";
  v.tile = "gry";
  v.icon = "i-cap";
  v.value = "Back + RB";
  v.what = "Opens and closes the menu from a controller. Bumpers switch tabs.";
  v.guest = "";
  DrawRow(dl, v, x0 + 116 * s, x1, s);

  // Keys for the rows you aim with, so you can close the menu, aim, and press.
  SectionStart(dl, "Aim keys", false, x0, x1, s);
  v.kind = Features::Kind::Button;
  v.name = "Make the enemy you aim at an ally";
  v.tile = "grn";
  v.icon = "i-skull";
  v.value = g_waitingKey == KeyFor::Ally ? "Press a key..." : cfg.allyKey ? KeyName(cfg.allyKey) : "None";
  v.what = "Click, then press a key. With the menu closed, that key turns the enemy you aim at. Backspace clears it.";
  v.guest = "Pick a key the game doesn't use. Works as a guest when the host runs Tavernkeep too.";
  if (DrawRow(dl, v, x0 + 116 * s, x1, s).clicked) g_waitingKey = KeyFor::Ally;
  v.name = "Spawn again where I aim";
  v.tile = "red";
  v.value = g_waitingKey == KeyFor::Spawn ? "Press a key..." : cfg.spawnKey ? KeyName(cfg.spawnKey) : "None";
  v.what = "Click, then press a key. With the menu closed, it repeats your last enemy or tower spawn where you aim. Backspace clears it.";
  if (DrawRow(dl, v, x0 + 116 * s, x1, s).clicked) g_waitingKey = KeyFor::Spawn;
  v.guest = "";

  SectionStart(dl, "Look", false, x0, x1, s);
  v.kind = Features::Kind::Slider;
  v.name = "Menu size";
  v.tile = "cyn";
  v.icon = "i-box";
  char buf[16];
  snprintf(buf, sizeof buf, "x %.2f", cfg.menuScale);
  v.value = buf;
  v.what = "Makes the menu bigger or smaller. It already follows your resolution.";
  RowInput in = DrawRow(dl, v, x0 + 116 * s, x1, s);
  if (in.left || in.right) {
    cfg.menuScale = std::clamp(cfg.menuScale + (in.right ? 0.05f : -0.05f), 0.5f, 2.0f);
    Config::Save();
  }
  SectionStart(dl, "Settings", false, x0, x1, s);
  v.kind = Features::Kind::Toggle;
  v.on = cfg.rememberRows;
  v.value.clear();
  v.name = "Remember my settings";
  v.tile = "grn";
  v.icon = "i-star";
  v.what = "Keeps which rows you have on, and their numbers, for the next time you start the game.";
  v.guest = "Buttons aren't kept, since they act the moment you click them. Turning this off forgets the saved rows.";
  if (DrawRow(dl, v, x0 + 116 * s, x1, s).clicked) {
    cfg.rememberRows = !cfg.rememberRows;
    if (!cfg.rememberRows) Config::ClearSection(L"Rows");
    Config::Save();
  }
  v.guest = "";
  v.on = false;

  v.kind = Features::Kind::Button;
  v.value = "Show";
  v.name = "First-run warning";
  v.tile = "red";
  v.icon = "i-skull";
  v.what = "Shows the warning about changes being saved to your hero again.";
  if (DrawRow(dl, v, x0 + 116 * s, x1, s).clicked) {
    cfg.warningSeen = false;
    Config::Save();
  }
}

void DrawSearch(ImDrawList* dl, float x0, float x1, float s) {
  bool first = true, any = false;
  for (auto& tab : Features::All()) {
    bool header = false;
    for (auto& sec : tab.sections)
      for (auto& row : sec.rows) {
        if (!Contains(row.name, g_search) && !Contains(row.what, g_search)) continue;
        if (!header) {
          SectionStart(dl, tab.name, first, x0, x1, s);
          first = false;
          header = true;
        }
        FeatureRow(dl, row, x0 + 116 * s, x1, s);
        any = true;
      }
    if (header) ImGui::SetCursorScreenPos(ImGui::GetCursorScreenPos() + ImVec2(0, 5 * s));
  }
  if (!any) Skin::Text(dl, Skin::BodyFont(), 21, ImGui::GetCursorScreenPos() + ImVec2(10 * s, 10 * s), Cream, "Nothing matches that.", s);
}

bool BigButton(ImDrawList* dl, const char* label, ImVec2 a, float w, bool gold, ImU32 textCol, float s) {
  ImVec2 b = a + ImVec2(w, 58 * s);
  ImGui::SetCursorScreenPos(a);
  bool clicked = ImGui::InvisibleButton(label, b - a);
  Skin::ButtonFace(dl, a, b, gold, ImGui::IsItemHovered(), s);
  ImVec2 ts = Skin::TextSize(Skin::BodyFont(), 25, label, s);
  Skin::Text(dl, Skin::BodyFont(), 25, (a + b - ts) * 0.5f, textCol, label, s, 2.0f);
  return clicked;
}

// Wood plank with the storybook title on it.
void TitlePlank(ImDrawList* dl, ImVec2 a, ImVec2 b, const char* title, float s) {
  Skin::Plank(dl, a, b, s);
  float w = Skin::BrandTitleWidth(s, title);
  Skin::BrandTitle(dl, ImVec2((a.x + b.x - w) / 2, (a.y + b.y) / 2 - 6 * s), s, title);
}

Result DrawWarning(ImDrawList* dl, float W, float H, float s) {
  auto& cfg = Config::Get();
  ImVec2 a((W - 800 * s) / 2, (H - 450 * s) / 2), b = a + ImVec2(800, 450) * s;
  Skin::Panel(dl, a, b, s);
  ImVec2 pa = a + ImVec2(7, 7) * s, pb = b - ImVec2(7, 7) * s;

  struct Piece { const char* text; ImU32 col; };
  const std::vector<std::vector<Piece>> lines = {
      {{"Some of what Tavernkeep changes is saved to your hero:", Cream}},
      {{"stats, levels, items and mana.", Cyan}},
      {},
      {{"In ", Cream}, {"Ranked", Skin::Col::Salmon}, {" games those changes go to your Ranked hero too.", Cream}},
      {{"Back up your heroes on the ", Cream}, {"Saves", Cyan}, {" page first if you want a way back.", Cream}},
      {},
      {{"Your game, your call.", Cream}},
  };
  ImFont* f = Skin::BodyFont();
  float y = pa.y + 64 * s, lineH = 21 * 1.32f * s;
  for (auto& line : lines) {
    float w = 0;
    for (auto& p : line) w += Skin::TextSize(f, 21, p.text, s).x;
    float x = (pa.x + pb.x - w) / 2;
    for (auto& p : line) {
      Skin::Text(dl, f, 21, ImVec2(x, y), p.col, p.text, s);
      x += Skin::TextSize(f, 21, p.text, s).x;
    }
    y += lineH;
  }

  Result result = Result::StayOpen;
  float bw = 210 * s, gap = 26 * s, by = pb.y - 24 * s - 58 * s, bx = (pa.x + pb.x - (bw * 2 + gap)) / 2;
  if (BigButton(dl, "Open Saves", ImVec2(bx, by), bw, false, Cyan, s)) {
    cfg.warningSeen = true;
    Config::Save();
    g_tab = (int)Features::All().size() - 1;
    g_page = Page::Tab;
  }
  if (BigButton(dl, "Got it", ImVec2(bx + bw + gap, by), bw, true, Skin::Col::Green, s)) {
    cfg.warningSeen = true;
    Config::Save();
  }
  Skin::Credit(dl, ImVec2((a.x + b.x) / 2, b.y - 4 * s), s);
  TitlePlank(dl, ImVec2(a.x + 30 * s, a.y - 8 * s), ImVec2(a.x + 470 * s, a.y + 58 * s), "^Before you start", s);
  return result;
}

Result DrawMain(ImDrawList* dl, float W, float H, float s) {
  auto& cfg = Config::Get();
  const auto& tabs = Features::All();
  Result result = Result::StayOpen;

  // With a side panel open, the menu moves left to make room for it.
  const Feat::Def* panelDef = Feat::OpenPanel() ? Feat::FindDef(Feat::OpenPanel()) : nullptr;
  float sideW = panelDef ? 416 * s : 0;
  ImVec2 a((W - 940 * s - sideW) / 2, (H - 826 * s) / 2 + 40 * s), b = a + ImVec2(940, 752) * s;
  Skin::Panel(dl, a, b, s);
  ImVec2 pa = a + ImVec2(7, 7) * s, pb = b - ImVec2(7, 7) * s;
  ImFont* f = Skin::BodyFont();

  // Tabs down the left. Bumpers on a pad move between them.
  if (ImGui::IsKeyPressed(ImGuiKey_GamepadL1)) { g_tab = (g_tab + (int)tabs.size() - 1) % (int)tabs.size(); g_page = Page::Tab; g_search[0] = 0; }
  if (ImGui::IsKeyPressed(ImGuiKey_GamepadR1)) { g_tab = (g_tab + 1) % (int)tabs.size(); g_page = Page::Tab; g_search[0] = 0; }
  float tx = pa.x + 20 * s, ty = pa.y + 98 * s;
  for (int i = 0; i < (int)tabs.size(); ++i) {
    bool on = g_page == Page::Tab && i == g_tab && !g_search[0];
    ImGui::SetCursorScreenPos(ImVec2(tx, ty));
    ImGui::PushID(i);
    if (ImGui::InvisibleButton("tab", ImVec2(72, 69) * s)) { g_tab = i; g_page = Page::Tab; g_search[0] = 0; }
    ImGui::PopID();
    Skin::Tile(dl, ImVec2(tx + 14 * s, ty), 44, tabs[i].tile, tabs[i].icon, on, false, s);
    ImVec2 ts = Skin::TextSize(f, 13, tabs[i].name, s);
    Skin::Text(dl, f, 13, ImVec2(tx + 36 * s - ts.x / 2, ty + 50 * s), Cream, tabs[i].name, s);
    ty += 69 * s;
  }
  float dvx = pa.x + 122 * s;
  Skin::Gradient(dl, ImVec2(dvx, pa.y + 96 * s), ImVec2(dvx + 4 * s, pb.y - 20 * s), 2 * s,
                 {{0, IM_COL32(46, 37, 22, 255)}, {0.5f, IM_COL32(90, 74, 46, 255)}, {1, IM_COL32(46, 37, 22, 255)}});
  dl->AddLine(ImVec2(dvx + 4.5f * s, pa.y + 96 * s), ImVec2(dvx + 4.5f * s, pb.y - 20 * s), IM_COL32(255, 240, 200, 64), 1 * s);

  // Page title and search box.
  float cx0 = pa.x + 146 * s, cx1 = pb.x - 26 * s, cy0 = pa.y + 96 * s;
  const char* title = g_search[0] ? "Search" : g_page == Page::Hotkeys ? "Hotkeys" : tabs[g_tab].name;
  g_shownTab = (!g_search[0] && g_page == Page::Tab) ? tabs[g_tab].name : nullptr;
  Skin::Text(dl, f, 34, ImVec2(cx0, cy0), Cream, title, s, 2.0f);
  ImVec2 sa(cx1 - 250 * s, cy0 + 4 * s), sb = sa + ImVec2(250, 34) * s;
  Skin::Plate(dl, sa, sb, s);
  float fpx = Skin::BodyPx(16, s);
  ImGui::PushFont(f, fpx);
  ImGui::PushStyleColor(ImGuiCol_FrameBg, IM_COL32(0, 0, 0, 0));
  ImGui::PushStyleColor(ImGuiCol_Text, White);
  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(12 * s, (34 * s - fpx) / 2));
  ImGui::SetCursorScreenPos(sa);
  ImGui::SetNextItemWidth(250 * s);
  ImGui::InputText("##search", g_search, sizeof g_search);
  bool searchActive = ImGui::IsItemActive();
  ImGui::PopStyleVar();
  ImGui::PopStyleColor(2);
  ImGui::PopFont();
  if (!g_search[0] && !searchActive) dl->AddText(f, fpx, ImVec2(sa.x + 12 * s, sa.y + (34 * s - fpx) / 2), IM_COL32(143, 138, 126, 255), "Find a feature...");

  // Rows, scrolling inside the space above the details strip.
  // The details strip sits above the buttons. It is two lines tall, and grows upward when the text
  // needs more, so the list above it gets a little shorter instead of the text spilling out.
  float dBottom = pb.y - 106 * s, dLeft = pa.x + 144 * s, dRight = pb.x - 26 * s;
  float px = Skin::BodyPx(17, s), gpx = Skin::BodyPx(15, s);
  std::string head = g_detailName + ".";
  float hw = f->CalcTextSizeA(px, FLT_MAX, 0, head.c_str()).x + 6 * s;
  float textLeft = dLeft + 16 * s;
  float whatWrap = dRight - textLeft - hw - 16 * s, guestWrap = dRight - textLeft - 16 * s;
  float whatH = f->CalcTextSizeA(px, FLT_MAX, whatWrap, g_detailWhat.c_str()).y;
  float guestY = std::max(px * 1.25f, whatH + px * 0.25f);
  float guestH = g_detailGuest.empty() ? 0 : f->CalcTextSizeA(gpx, FLT_MAX, guestWrap, g_detailGuest.c_str()).y;
  float dTop = std::min(pb.y - 168 * s, dBottom - (9 * s + guestY + guestH + 10 * s));
  // The list starts a little left of the content edge, so outlines and shadows on that edge aren't cut off.
  float bleed = 8 * s;
  ImGui::SetCursorScreenPos(ImVec2(cx0 - bleed, cy0 + 52 * s));
  ImGui::PushStyleColor(ImGuiCol_ScrollbarBg, IM_COL32(60, 48, 28, 60));
  ImGui::PushStyleColor(ImGuiCol_ScrollbarGrab, IM_COL32(110, 84, 46, 220));
  ImGui::PushStyleColor(ImGuiCol_ScrollbarGrabHovered, IM_COL32(140, 108, 60, 230));
  ImGui::PushStyleColor(ImGuiCol_ScrollbarGrabActive, IM_COL32(160, 124, 70, 240));
  ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize, 12 * s);
  ImGui::BeginChild("rows", ImVec2(cx1 - cx0 + 14 * s + bleed, dTop - 8 * s - (cy0 + 52 * s)), ImGuiChildFlags_None, ImGuiWindowFlags_NoBackground);
  {
    ImDrawList* cdl = ImGui::GetWindowDrawList();
    float x0 = ImGui::GetCursorScreenPos().x + bleed, x1 = x0 + (cx1 - cx0);
    if (g_search[0]) DrawSearch(cdl, x0, x1, s);
    else if (g_page == Page::Hotkeys) DrawHotkeys(cdl, x0, x1, s);
    else if (g_tab == 0) DrawHome(cdl, x0, x1, s);
    else DrawFeatureSections(cdl, tabs[g_tab].sections, x0, x1, s);
    ImGui::Dummy(ImVec2(1, 4 * s));
  }
  ImGui::EndChild();
  ImGui::PopStyleVar();
  ImGui::PopStyleColor(4);

  // Details strip for whatever the pointer is over.
  ImVec2 da(dLeft, dTop), db(dRight, dBottom);
  Skin::DetailsBox(dl, da, db, s);
  {
    ImVec2 p(textLeft, dTop + 9 * s);
    dl->AddText(f, px, p, Skin::Col::Gold, head.c_str());
    dl->AddText(f, px, p + ImVec2(hw, 0), IM_COL32(241, 230, 200, 255), g_detailWhat.c_str(), nullptr, whatWrap);
    dl->AddText(f, gpx, p + ImVec2(0, guestY), Cyan, g_detailGuest.c_str(), nullptr, guestWrap);
  }

  // Bottom buttons.
  float bw = 210 * s, gap = 26 * s, by = pb.y - 24 * s - 58 * s;
  float bx = (pa.x + 124 * s + pb.x - (bw * 3 + gap * 2)) / 2;
  if (BigButton(dl, "Reset All", ImVec2(bx, by), bw, false, White, s)) {
    // Turns every feature off. Your menu key and size stay as you set them.
    Feat::ResetAll();
  }
  if (BigButton(dl, "Hotkeys", ImVec2(bx + bw + gap, by), bw, false, Cyan, s)) {
    g_page = g_page == Page::Hotkeys ? Page::Tab : Page::Hotkeys;
    g_search[0] = 0;
  }
  if (BigButton(dl, "Close", ImVec2(bx + (bw + gap) * 2, by), bw, true, White, s)) result = Result::Close;

  Skin::Credit(dl, ImVec2((a.x + b.x) / 2, b.y - 4 * s), s);

  // Header: title plank, portrait ring, and who you are in this game.
  float hx0 = a.x + 22 * s, hx1 = b.x - 22 * s, hy = a.y - 40 * s;
  TitlePlank(dl, ImVec2(hx0, hy + 30 * s), ImVec2(hx0 + 350 * s, hy + 96 * s), "^Tavern^keep", s);
  ImVec2 ra(hx1 - 330 * s, hy + 30 * s), rb(hx1, hy + 96 * s);
  Skin::Plank(dl, ra, rb, s);
  {
    UE3::Game::Role role = UE3::Game::CurrentRole();
    bool guest = role == UE3::Game::Role::Guest;
    const char* badge = role == UE3::Game::Role::Unknown ? "MENU" : guest ? "GUEST" : "HOST";
    const char* text = RoleText(role);
    float bwid = Skin::TextSize(f, 13, badge, s).x + 18 * s;
    float tw = Skin::TextSize(f, 17, text, s).x;
    float plateW = bwid + 10 * s + tw + 48 * s;
    ImVec2 ta((ra.x + rb.x - plateW) / 2, (ra.y + rb.y) / 2 - 21 * s), tb = ta + ImVec2(plateW, 42 * s);
    Skin::TitlePlate(dl, ta, tb, s);
    float my = (ta.y + tb.y) / 2;
    Skin::Badge kind = role == UE3::Game::Role::Unknown ? Skin::Badge::Local : guest ? Skin::Badge::ServerCall : Skin::Badge::Host;
    Skin::DrawBadge(dl, ImVec2(ta.x + 24 * s + bwid, my), kind, s, badge);
    Skin::Text(dl, f, 17, ImVec2(ta.x + 24 * s + bwid + 10 * s, my - Skin::TextSize(f, 17, text, s).y / 2), Cream, text, s);
  }
  Skin::PortraitRing(dl, ImVec2((a.x + b.x) / 2, hy + 64 * s), s);

  if (panelDef) {
    ImVec2 qa(b.x + 16 * s, a.y), qb(qa.x + 400 * s, b.y);
    Skin::Panel(dl, qa, qb, s, true);
    float x0 = qa.x + 24 * s, x1 = qb.x - 24 * s, y0 = qa.y + 24 * s, y1 = qb.y - 24 * s;
    // The body scrolls in its own area that stops above Close, so a tall panel can't run into it.
    // The scroll bar sits in the right margin, outside the panel's content width.
    ImGui::SetCursorScreenPos(ImVec2(x0, y0));
    ImGui::PushStyleColor(ImGuiCol_ScrollbarBg, IM_COL32(60, 48, 28, 60));
    ImGui::PushStyleColor(ImGuiCol_ScrollbarGrab, IM_COL32(110, 84, 46, 220));
    ImGui::PushStyleColor(ImGuiCol_ScrollbarGrabHovered, IM_COL32(140, 108, 60, 230));
    ImGui::PushStyleColor(ImGuiCol_ScrollbarGrabActive, IM_COL32(160, 124, 70, 240));
    ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize, 10 * s);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::BeginChild("panelbody", ImVec2(x1 - x0 + 16 * s, y1 - 54 * s - y0), ImGuiChildFlags_None, ImGuiWindowFlags_NoBackground);
    Panels::Begin(x0, ImGui::GetCursorScreenPos().y, x1, y1 - 54 * s, s);
    panelDef->panel(x0, y0, x1, y1 - 54 * s, s);
    Panels::End();
    ImGui::EndChild();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(4);
    ImGui::SetCursorScreenPos(ImVec2(x0, y1 - 46 * s));
    Panels::Begin(x0, y1 - 46 * s, x1, y1, s);
    if (Panels::Button("Close panel", s, false)) Feat::SetOpenPanel(nullptr);
    Panels::End();
  }
  return result;
}

}  // namespace

bool WaitingForKey() { return g_waitingKey != KeyFor::None; }

const char* ShownTab() { return Overlay::IsBlockingInput() ? g_shownTab.load() : nullptr; }

void KeyChosen(int vk) {
  auto& cfg = Config::Get();
  KeyFor which = g_waitingKey.exchange(KeyFor::None);
  if (vk == VK_ESCAPE) return;
  bool clear = vk == VK_BACK || vk == VK_DELETE;
  if (which == KeyFor::Menu && !clear) cfg.menuKey = vk;
  else if (which == KeyFor::Ally) cfg.allyKey = clear ? 0 : vk;
  else if (which == KeyFor::Spawn) cfg.spawnKey = clear ? 0 : vk;
  else return;
  Config::Save();
}

Result Draw(float W, float H) {
  float s = H / 900.0f * Config::Get().menuScale;
  ImGui::SetNextWindowPos(ImVec2(0, 0));
  ImGui::SetNextWindowSize(ImVec2(W, H));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
  ImGui::Begin("##tavernkeep", nullptr,
               ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                   ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollWithMouse);
  ImDrawList* dl = ImGui::GetWindowDrawList();
  Result r = Config::Get().warningSeen ? DrawMain(dl, W, H, s) : DrawWarning(dl, W, H, s);
  if (ImGui::IsKeyPressed(ImGuiKey_Escape) && g_waitingKey == KeyFor::None) r = Result::Close;
  ImGui::End();
  ImGui::PopStyleVar(2);
  return r;
}

}  // namespace Menu
