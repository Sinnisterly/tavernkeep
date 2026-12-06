#include "features/Scene.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <mutex>

#include "features/Feature.h"
#include "render/Skin.h"

namespace Scene {
namespace {

struct Frame {
  View view;
  std::vector<Mark> marks;
  std::vector<std::string> info;
};

std::mutex g_mutex;
Frame g_building, g_ready;

bool On(const char* row) {
  Feat::Live* l = Feat::FindLive(row);
  return l && l->on.load();
}

int Pick(const char* row, int fallback) {
  Feat::Live* l = Feat::FindLive(row);
  return l ? (int)(l->value.load() + 0.5f) : fallback;
}

float Value(const char* row, float fallback) {
  Feat::Live* l = Feat::FindLive(row);
  return l ? l->value.load() : fallback;
}

// Camera axes from an Unreal rotation. Roll is ignored, the game never rolls the camera.
struct Axes {
  Vec fwd, right, up;
};

Axes AxesOf(const View& v) {
  const float k = 3.14159265f * 2 / 65536.0f;
  float p = v.pitch * k, y = v.yaw * k;
  Axes a;
  a.fwd = {std::cos(p) * std::cos(y), std::cos(p) * std::sin(y), std::sin(p)};
  a.right = {-std::sin(y), std::cos(y), 0};
  a.up = {-std::sin(p) * std::cos(y), -std::sin(p) * std::sin(y), std::cos(p)};
  return a;
}

float Dot(const Vec& a, const Vec& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec Sub(const Vec& a, const Vec& b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }

struct Projector {
  View v;
  Axes ax;
  float W, H, focal;

  // Returns false when the point is behind the camera.
  bool ToScreen(const Vec& p, ImVec2& out) const {
    Vec d = Sub(p, v.loc);
    float z = Dot(d, ax.fwd);
    if (z < 1) return false;
    out.x = W / 2 + Dot(d, ax.right) / z * focal;
    out.y = H / 2 - Dot(d, ax.up) / z * focal;
    return true;
  }
  // Direction on screen towards a point, even behind the camera. For the edge arrows.
  ImVec2 Direction(const Vec& p) const {
    Vec d = Sub(p, v.loc);
    float x = Dot(d, ax.right), y = -Dot(d, ax.up);
    float len = std::sqrt(x * x + y * y);
    return len > 0 ? ImVec2(x / len, y / len) : ImVec2(0, -1);
  }
};

void OutlinedText(ImDrawList* dl, ImVec2 centreTop, ImU32 col, const char* text, float px) {
  ImFont* f = Skin::BodyFont();
  ImVec2 ts = f->CalcTextSizeA(px, FLT_MAX, 0, text);
  ImVec2 p(centreTop.x - ts.x / 2, centreTop.y);
  for (int dx = -1; dx <= 1; ++dx)
    for (int dy = -1; dy <= 1; ++dy)
      if (dx || dy) dl->AddText(f, px, p + ImVec2((float)dx, (float)dy), IM_COL32(16, 10, 5, 220), text);
  dl->AddText(f, px, p, col, text);
}

void HealthBar(ImDrawList* dl, ImVec2 a, float w, float pct) {
  pct = std::clamp(pct, 0.0f, 1.0f);
  ImVec2 b = a + ImVec2(w, 5);
  dl->AddRectFilled(a - ImVec2(1, 1), b + ImVec2(1, 1), IM_COL32(16, 10, 5, 220), 2);
  ImU32 col = pct > 0.5f ? IM_COL32(134, 255, 92, 255) : pct > 0.25f ? IM_COL32(255, 211, 90, 255) : IM_COL32(255, 122, 114, 255);
  dl->AddRectFilled(a, ImVec2(a.x + w * pct, b.y), col, 2);
}

void Corners(ImDrawList* dl, ImVec2 a, ImVec2 b, ImU32 col) {
  float lx = (b.x - a.x) * 0.25f, ly = (b.y - a.y) * 0.2f;
  auto seg = [&](ImVec2 p, ImVec2 q) {
    dl->AddLine(p, q, IM_COL32(16, 10, 5, 200), 3);
    dl->AddLine(p, q, col, 1.5f);
  };
  seg(a, ImVec2(a.x + lx, a.y)); seg(a, ImVec2(a.x, a.y + ly));
  seg(ImVec2(b.x, a.y), ImVec2(b.x - lx, a.y)); seg(ImVec2(b.x, a.y), ImVec2(b.x, a.y + ly));
  seg(ImVec2(a.x, b.y), ImVec2(a.x + lx, b.y)); seg(ImVec2(a.x, b.y), ImVec2(a.x, b.y - ly));
  seg(b, ImVec2(b.x - lx, b.y)); seg(b, ImVec2(b.x, b.y - ly));
}

void Box3D(ImDrawList* dl, const Projector& pr, const Mark& m, ImU32 col) {
  float r = m.radius;
  Vec c[8];
  for (int i = 0; i < 8; ++i)
    c[i] = {m.pos.x + ((i & 1) ? r : -r), m.pos.y + ((i & 2) ? r : -r), m.pos.z + ((i & 4) ? m.height : 0)};
  ImVec2 s[8];
  for (int i = 0; i < 8; ++i)
    if (!pr.ToScreen(c[i], s[i])) return;
  const int edges[12][2] = {{0, 1}, {1, 3}, {3, 2}, {2, 0}, {4, 5}, {5, 7}, {7, 6}, {6, 4}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
  for (auto& e : edges) dl->AddLine(s[e[0]], s[e[1]], col, 1.5f);
}

void Ring(ImDrawList* dl, const Projector& pr, const Mark& m) {
  const int n = 48;
  ImVec2 prev;
  bool havePrev = false;
  for (int i = 0; i <= n; ++i) {
    float t = i * 6.2831853f / n;
    ImVec2 p;
    bool ok = pr.ToScreen({m.pos.x + std::cos(t) * m.radius, m.pos.y + std::sin(t) * m.radius, m.pos.z}, p);
    if (ok && havePrev) {
      dl->AddLine(prev, p, IM_COL32(16, 10, 5, 140), 3.5f);
      dl->AddLine(prev, p, m.col, 1.8f);
    }
    prev = p;
    havePrev = ok;
  }
}

void DrawActor(ImDrawList* dl, const Projector& pr, const Mark& m) {
  bool isEnemy = m.kind == Kind::Enemy;
  bool esp = isEnemy ? On("Show enemies") : true;
  bool labelsOnly = isEnemy && !esp;  // the Combat tab's enemy labels without the rest of ESP
  if (isEnemy && !esp && !On("Enemy labels")) return;

  float dist = Metres(std::sqrt(Dot(Sub(m.pos, pr.v.loc), Sub(m.pos, pr.v.loc))));
  if (!labelsOnly) {
    float maxDist = Value("Max distance", 60);
    bool bossPass = m.boss && On("Always show bosses");
    if (maxDist > 0 && dist > maxDist && !bossPass) return;
    if (On("Only when in sight") && !m.inSight && !bossPass) return;
  }

  ImU32 col = m.col;
  if (isEnemy) col = m.boss ? IM_COL32(214, 140, 255, 255) : (m.health >= 0 && m.health < 0.3f) ? IM_COL32(255, 170, 80, 255) : IM_COL32(255, 96, 86, 255);

  ImVec2 feet, head;
  bool onFeet = pr.ToScreen(m.pos, feet);
  bool onHead = pr.ToScreen({m.pos.x, m.pos.y, m.pos.z + m.height}, head);
  if (!onFeet || !onHead) {
    if (!labelsOnly && On("Off-screen arrows")) {
      ImVec2 d = pr.Direction(m.pos);
      ImVec2 c(pr.W / 2 + d.x * (pr.H * 0.42f), pr.H / 2 + d.y * (pr.H * 0.42f));
      ImVec2 side(-d.y, d.x);
      dl->AddTriangleFilled(c + d * 14, c - d * 6 + side * 9, c - d * 6 - side * 9, col);
      dl->AddTriangle(c + d * 14, c - d * 6 + side * 9, c - d * 6 - side * 9, IM_COL32(16, 10, 5, 220), 1.5f);
    }
    return;
  }
  float h = std::max(feet.y - head.y, 8.0f), w = h * 0.55f;
  ImVec2 a(head.x - w / 2, head.y), b(head.x + w / 2, feet.y);
  if (head.x < -200 || head.x > pr.W + 200 || head.y > pr.H + 200 || feet.y < -200) return;

  if (!labelsOnly) {
    switch (Pick("Boxes", 2)) {
      case 1:
        dl->AddRect(a, b, IM_COL32(16, 10, 5, 200), 0.0f, 0, 3.0f);
        dl->AddRect(a, b, col, 0.0f, 0, 1.5f);
        break;
      case 2: Corners(dl, a, b, col); break;
      case 3: Box3D(dl, pr, m, col); break;
      default: break;
    }
    switch (Pick("Lines", 1)) {
      case 1: dl->AddLine(ImVec2(pr.W / 2, pr.H), ImVec2(head.x, feet.y), col, 1.2f); break;
      case 2: dl->AddLine(ImVec2(pr.W / 2, pr.H / 2), ImVec2(head.x, (a.y + b.y) / 2), col, 1.2f); break;
      default: break;
    }
  }
  float y = a.y - 6;
  bool bars = labelsOnly || On("Health bars") || !isEnemy;
  if (bars && m.health >= 0) {
    y -= 7;
    HealthBar(dl, ImVec2(head.x - 26, y), 52, m.health);
  }
  bool names = labelsOnly || On("Name and level") || !isEnemy;
  std::string line = names ? m.label : std::string();
  if (!labelsOnly && On("Distance")) {
    char buf[32];
    snprintf(buf, sizeof buf, "%s%.0f m", line.empty() ? "" : "  ", dist);
    line += buf;
  }
  if (!line.empty()) {
    y -= 17;
    OutlinedText(dl, ImVec2(head.x, y), IM_COL32(255, 243, 184, 255), line.c_str(), 15);
  }
  if (names && !m.sub.empty()) OutlinedText(dl, ImVec2(head.x, b.y + 2), IM_COL32(220, 214, 200, 255), m.sub.c_str(), 13);
}

}  // namespace

void Begin(const View& v) {
  g_building = {};
  g_building.view = v;
}

void Add(Mark m) { g_building.marks.push_back(std::move(m)); }
void Info(std::string line) { g_building.info.push_back(std::move(line)); }

void Commit() {
  std::lock_guard lock(g_mutex);
  g_ready = std::move(g_building);
  g_building = {};
}

bool HasAnything() {
  std::lock_guard lock(g_mutex);
  return !g_ready.marks.empty() || !g_ready.info.empty();
}

void Draw(ImDrawList* dl, float W, float H) {
  Frame f;
  {
    std::lock_guard lock(g_mutex);
    f = g_ready;
  }
  if (f.marks.empty() && f.info.empty()) return;
  Projector pr{f.view, AxesOf(f.view), W, H, 0};
  pr.focal = (W / 2) / std::tan(std::clamp(f.view.fov, 10.0f, 170.0f) * 3.14159265f / 360.0f);

  for (auto& m : f.marks) {
    switch (m.kind) {
      case Kind::Ring: Ring(dl, pr, m); break;
      case Kind::Text: {
        ImVec2 p;
        if (pr.ToScreen(m.pos, p)) OutlinedText(dl, p, m.col, m.label.c_str(), 20);
        break;
      }
      default: DrawActor(dl, pr, m); break;
    }
  }

  if (!f.info.empty()) {
    ImFont* font = Skin::BodyFont();
    float px = std::max(15.0f, H / 60.0f), lineH = px * 1.3f;
    float w = 0;
    for (auto& l : f.info) w = std::max(w, font->CalcTextSizeA(px, FLT_MAX, 0, l.c_str()).x);
    ImVec2 a(18, H * 0.2f), b(a.x + w + 24, a.y + lineH * f.info.size() + 14);
    dl->AddRectFilled(a, b, IM_COL32(33, 24, 12, 170), 8);
    dl->AddRect(a, b, IM_COL32(150, 116, 60, 200), 8, 0, 1.5f);
    float y = a.y + 7;
    for (auto& l : f.info) {
      dl->AddText(font, px, ImVec2(a.x + 13, y + 1), IM_COL32(16, 10, 5, 255), l.c_str());
      dl->AddText(font, px, ImVec2(a.x + 12, y), IM_COL32(255, 243, 184, 255), l.c_str());
      y += lineH;
    }
  }
}

}  // namespace Scene
