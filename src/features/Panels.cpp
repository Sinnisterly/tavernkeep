#include "features/Panels.h"

#include <algorithm>

#include "render/Skin.h"

namespace Panels {
namespace {

float g_x0 = 0, g_x1 = 0, g_s = 1;

float Width() { return g_x1 - g_x0; }

void NewLine(float h) { ImGui::SetCursorScreenPos(ImVec2(g_x0, ImGui::GetCursorScreenPos().y + h)); }

}  // namespace

void Begin(float x0, float y0, float x1, float, float s) {
  g_x0 = x0;
  g_x1 = x1;
  g_s = s;
  ImGui::SetCursorScreenPos(ImVec2(x0, y0));
}

// ImGui wants an item after the cursor was moved, or it complains when the window or list ends.
void End() { ImGui::Dummy(ImVec2(0, 0)); }

void Title(const char* text) {
  ImDrawList* dl = ImGui::GetWindowDrawList();
  ImVec2 p = ImGui::GetCursorScreenPos();
  Skin::Text(dl, Skin::BodyFont(), 28, p, Skin::Col::Cream, text, g_s, 2.0f);
  NewLine(Skin::TextSize(Skin::BodyFont(), 28, text, g_s).y + 6 * g_s);
}

void Note(const char* text) {
  ImDrawList* dl = ImGui::GetWindowDrawList();
  ImFont* f = Skin::BodyFont();
  float px = Skin::BodyPx(15, g_s);
  ImVec2 p = ImGui::GetCursorScreenPos();
  ImVec2 ts = f->CalcTextSizeA(px, FLT_MAX, Width(), text);
  dl->AddText(f, px, p, Skin::Col::Cyan, text, nullptr, Width());
  NewLine(ts.y + 8 * g_s);
}

void Gap(float px) { NewLine(px * g_s); }

bool TextBox(const char* id, char* buf, int size, float s) {
  ImDrawList* dl = ImGui::GetWindowDrawList();
  ImVec2 a = ImGui::GetCursorScreenPos(), b = a + ImVec2(Width(), 36 * s);
  Skin::Plate(dl, a, b, s);
  float px = Skin::BodyPx(17, s);
  ImGui::PushFont(Skin::BodyFont(), px);
  ImGui::PushStyleColor(ImGuiCol_FrameBg, IM_COL32(0, 0, 0, 0));
  ImGui::PushStyleColor(ImGuiCol_Text, Skin::Col::White);
  ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(12 * s, (36 * s - px) / 2));
  ImGui::SetNextItemWidth(Width());
  bool changed = ImGui::InputText(id, buf, size);
  ImGui::PopStyleVar();
  ImGui::PopStyleColor(2);
  ImGui::PopFont();
  ImGui::SetCursorScreenPos(ImVec2(g_x0, b.y + 8 * s));
  return changed;
}

bool Button(const char* label, float s, bool gold) {
  ImDrawList* dl = ImGui::GetWindowDrawList();
  ImVec2 a = ImGui::GetCursorScreenPos(), b = a + ImVec2(Width(), 46 * s);
  bool clicked = ImGui::InvisibleButton(label, b - a);
  Skin::ButtonFace(dl, a, b, gold, ImGui::IsItemHovered(), s);
  ImVec2 ts = Skin::TextSize(Skin::BodyFont(), 21, label, s);
  Skin::Text(dl, Skin::BodyFont(), 21, (a + b - ts) * 0.5f, Skin::Col::White, label, s, 2.0f);
  ImGui::SetCursorScreenPos(ImVec2(g_x0, b.y + 8 * g_s));
  return clicked;
}

void BeginList(const char* id, float heightPx) {
  ImGui::PushStyleColor(ImGuiCol_ScrollbarBg, IM_COL32(60, 48, 28, 60));
  ImGui::PushStyleColor(ImGuiCol_ScrollbarGrab, IM_COL32(110, 84, 46, 220));
  ImGui::PushStyleColor(ImGuiCol_ScrollbarGrabHovered, IM_COL32(140, 108, 60, 230));
  ImGui::PushStyleColor(ImGuiCol_ScrollbarGrabActive, IM_COL32(160, 124, 70, 240));
  ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize, 10 * g_s);
  ImVec2 a = ImGui::GetCursorScreenPos();
  ImGui::GetWindowDrawList()->AddRectFilled(a, a + ImVec2(Width(), heightPx * g_s), IM_COL32(30, 22, 12, 90), 8 * g_s);
  ImGui::BeginChild(id, ImVec2(Width(), heightPx * g_s), ImGuiChildFlags_None, ImGuiWindowFlags_NoBackground);
}

bool Item(const char* id, const char* label, const char* sub, bool selected, ImTextureID icon) {
  ImDrawList* dl = ImGui::GetWindowDrawList();
  float s = g_s, w = ImGui::GetContentRegionAvail().x, h = 46 * s;
  ImVec2 a = ImGui::GetCursorScreenPos(), b = a + ImVec2(w, h);
  ImGui::PushID(id);
  bool clicked = ImGui::InvisibleButton("item", ImVec2(w, h));
  ImGui::PopID();
  bool hovered = ImGui::IsItemHovered();
  if (selected) dl->AddRectFilled(a, b, IM_COL32(255, 211, 90, 60), 7 * s);
  else if (hovered) dl->AddRectFilled(a, b, IM_COL32(255, 245, 210, 40), 7 * s);
  if (selected) dl->AddRect(a, b, IM_COL32(255, 211, 90, 200), 7 * s, 0, 1.5f * s);
  // Icon slot. Empty frame when the game's picture isn't available.
  ImVec2 ia = a + ImVec2(5, 5) * s, ib = ia + ImVec2(36, 36) * s;
  dl->AddRectFilled(ia, ib, IM_COL32(20, 14, 8, 200), 5 * s);
  if (icon != ImTextureID_Invalid) dl->AddImage(icon, ia + ImVec2(1, 1) * s, ib - ImVec2(1, 1) * s);
  dl->AddRect(ia, ib, IM_COL32(150, 116, 60, 220), 5 * s, 0, 1.2f * s);
  ImFont* f = Skin::BodyFont();
  float px = Skin::BodyPx(16, s), spx = Skin::BodyPx(13, s);
  float tx = ib.x + 9 * s;
  if (sub && *sub) {
    dl->AddText(f, px, ImVec2(tx, a.y + 5 * s), Skin::Col::White, label);
    dl->AddText(f, spx, ImVec2(tx, a.y + 5 * s + px), Skin::Col::Grey, sub);
  } else {
    dl->AddText(f, px, ImVec2(tx, a.y + (h - px) / 2), Skin::Col::White, label);
  }
  return clicked;
}

void EndList() {
  ImGui::Dummy(ImVec2(0, 0));
  ImGui::EndChild();
  ImGui::PopStyleVar();
  ImGui::PopStyleColor(4);
  ImGui::SetCursorScreenPos(ImVec2(g_x0, ImGui::GetCursorScreenPos().y + 8 * g_s));
}

int Stepper(const char* id, const char* label, const char* value) {
  ImDrawList* dl = ImGui::GetWindowDrawList();
  float s = g_s;
  ImVec2 a = ImGui::GetCursorScreenPos();
  float h = 34 * s, my = a.y + h / 2;
  ImFont* f = Skin::BodyFont();
  Skin::Text(dl, f, 17, ImVec2(a.x, my - Skin::TextSize(f, 17, label, s).y / 2), Skin::Col::Cream, label, s);
  float pw = 110 * s, right = g_x1 - 24 * s;
  ImVec2 pa(right - pw, my - 14 * s), pb(right, my + 14 * s);
  Skin::Plate(dl, pa, pb, s);
  ImVec2 ts = Skin::TextSize(f, 16, value, s);
  Skin::Text(dl, f, 16, ImVec2((pa.x + pb.x - ts.x) / 2, my - ts.y / 2), Skin::Col::White, value, s);
  ImVec2 lc(pa.x - 15 * s, my), rc(pb.x + 15 * s, my);
  Skin::Arrow(dl, lc, true, s);
  Skin::Arrow(dl, rc, false, s);
  int dir = 0;
  ImGui::PushID(id);
  ImGui::SetCursorScreenPos(lc - ImVec2(12, 14) * s);
  if (ImGui::InvisibleButton("l", ImVec2(24, 28) * s)) dir = -1;
  ImGui::SetCursorScreenPos(rc - ImVec2(12, 14) * s);
  if (ImGui::InvisibleButton("r", ImVec2(24, 28) * s)) dir = 1;
  ImGui::PopID();
  ImGui::SetCursorScreenPos(ImVec2(g_x0, a.y + h + 6 * s));
  return dir;
}

bool Check(const char* id, const char* label, bool* on) {
  ImDrawList* dl = ImGui::GetWindowDrawList();
  float s = g_s;
  ImVec2 a = ImGui::GetCursorScreenPos();
  float h = 34 * s, my = a.y + h / 2, right = g_x1 - 24 * s;
  ImFont* f = Skin::BodyFont();
  ImVec2 ba(right - 28 * s, my - 14 * s), bb(right, my + 14 * s);
  Skin::Text(dl, f, 17, ImVec2(a.x, my - Skin::TextSize(f, 17, label, s).y / 2), Skin::Col::Cream, label, s);
  Skin::Plate(dl, ba, bb, s);
  if (*on) {
    ImVec2 p1(ba.x + 7 * s, my), p2(ba.x + 12 * s, bb.y - 8 * s), p3(bb.x - 6 * s, ba.y + 7 * s);
    dl->AddLine(p1, p2, IM_COL32(255, 211, 90, 255), 3 * s);
    dl->AddLine(p2, p3, IM_COL32(255, 211, 90, 255), 3 * s);
  }
  ImGui::SetCursorScreenPos(a);
  bool clicked = ImGui::InvisibleButton(id, ImVec2(g_x1 - g_x0, h));
  if (clicked) *on = !*on;
  ImGui::SetCursorScreenPos(ImVec2(g_x0, a.y + h + 6 * s));
  return clicked;
}

}  // namespace Panels
