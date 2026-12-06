#include "render/Skin.h"

#include <windows.h>
#include <d3d9.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include <imgui_internal.h>

#define NANOSVG_IMPLEMENTATION
#include <nanosvg.h>
#define NANOSVGRAST_IMPLEMENTATION
#include <nanosvgrast.h>

#include "Brand.h"
#include "core/Log.h"

namespace Skin {
namespace {

IDirect3DDevice9* g_device = nullptr;
std::vector<IDirect3DTexture9*> g_textures;
std::map<std::string, Image> g_art;
Image g_missing;
ImFont* g_body = nullptr;
ImFont* g_title = nullptr;
float g_bodyEm = 1.0f;   // CSS px to ImGui size for the body font
float g_titleEm = 1.0f;  // same for the title font

// ---------- Resources ----------

HMODULE ThisModule() {
  HMODULE m = nullptr;
  GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                     reinterpret_cast<LPCWSTR>(&ThisModule), &m);
  return m;
}

// Resource names follow tools/make_art.py: capitals, with - turned into _.
bool Resource(const std::string& name, const void*& data, DWORD& size) {
  std::wstring w;
  for (char c : name) w += (wchar_t)(c == '-' ? '_' : std::toupper((unsigned char)c));
  HMODULE m = ThisModule();
  HRSRC r = FindResourceW(m, w.c_str(), MAKEINTRESOURCEW(10));  // RT_RCDATA
  if (!r) return false;
  HGLOBAL h = LoadResource(m, r);
  data = h ? LockResource(h) : nullptr;
  size = SizeofResource(m, r);
  return data && size;
}

// CSS sizes text by the em box, ImGui by ascent minus descent. Read both from the font to convert.
float EmFactor(const void* ttf, DWORD size) {
  auto u16 = [&](const uint8_t* p) { return (uint16_t)((p[0] << 8) | p[1]); };
  auto s16 = [&](const uint8_t* p) { return (int16_t)u16(p); };
  auto u32 = [&](const uint8_t* p) { return (uint32_t)((p[0] << 24) | (p[1] << 16) | (p[2] << 8) | p[3]); };
  const uint8_t* b = static_cast<const uint8_t*>(ttf);
  if (size < 12) return 1.0f;
  int tables = u16(b + 4);
  uint32_t head = 0, hhea = 0;
  for (int i = 0; i < tables && 12 + i * 16 + 16 <= (int)size; ++i) {
    const uint8_t* t = b + 12 + i * 16;
    if (!std::memcmp(t, "head", 4)) head = u32(t + 8);
    if (!std::memcmp(t, "hhea", 4)) hhea = u32(t + 8);
  }
  if (!head || !hhea || head + 20 > size || hhea + 8 > size) return 1.0f;
  float upem = u16(b + head + 18);
  float asc = s16(b + hhea + 4), desc = s16(b + hhea + 6);
  return upem > 0 ? (asc - desc) / upem : 1.0f;
}

// ---------- Textures ----------

// Upload BGRA pixels with a full mip chain, so art stays clean when drawn small.
Image Upload(int w, int h, std::vector<uint8_t> bgra) {
  Image img;
  IDirect3DTexture9* tex = nullptr;
  if (FAILED(g_device->CreateTexture(w, h, 0, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex, nullptr)) || !tex) return img;
  DWORD levels = tex->GetLevelCount();
  int lw = w, lh = h;
  for (DWORD level = 0; level < levels; ++level) {
    D3DLOCKED_RECT lr;
    if (SUCCEEDED(tex->LockRect(level, &lr, nullptr, 0))) {
      for (int y = 0; y < lh; ++y) std::memcpy(static_cast<uint8_t*>(lr.pBits) + y * lr.Pitch, &bgra[(size_t)y * lw * 4], (size_t)lw * 4);
      tex->UnlockRect(level);
    }
    if (lw == 1 && lh == 1) break;
    // Next level: 2x2 box filter on premultiplied colour so edges don't go dark.
    int nw = std::max(1, lw / 2), nh = std::max(1, lh / 2);
    std::vector<uint8_t> next((size_t)nw * nh * 4);
    for (int y = 0; y < nh; ++y)
      for (int x = 0; x < nw; ++x) {
        float acc[4] = {};
        for (int dy = 0; dy < 2; ++dy)
          for (int dx = 0; dx < 2; ++dx) {
            int sx = std::min(lw - 1, x * 2 + dx), sy = std::min(lh - 1, y * 2 + dy);
            const uint8_t* p = &bgra[((size_t)sy * lw + sx) * 4];
            float a = p[3] / 255.0f;
            acc[0] += p[0] * a; acc[1] += p[1] * a; acc[2] += p[2] * a; acc[3] += a;
          }
        uint8_t* q = &next[((size_t)y * nw + x) * 4];
        float a = acc[3] / 4.0f;
        for (int c = 0; c < 3; ++c) q[c] = (uint8_t)(a > 0 ? std::min(255.0f, acc[c] / acc[3]) : 0);
        q[3] = (uint8_t)(a * 255.0f + 0.5f);
      }
    bgra.swap(next);
    lw = nw;
    lh = nh;
  }
  g_textures.push_back(tex);
  img.id = (ImTextureID)(intptr_t)tex;
  img.w = (float)w;
  img.h = (float)h;
  return img;
}

Image BakeSvg(const std::string& name) {
  const void* data;
  DWORD size;
  if (!Resource(name, data, size)) return {};
  std::string text(static_cast<const char*>(data), size);  // NanoSVG edits the text while parsing
  NSVGimage* svg = nsvgParse(text.data(), "px", 96.0f);
  if (!svg || svg->width <= 0) { if (svg) nsvgDelete(svg); return {}; }
  float k = std::clamp(256.0f / std::max(svg->width, svg->height), 0.5f, 4.0f);
  int w = (int)std::ceil(svg->width * k), h = (int)std::ceil(svg->height * k);
  std::vector<uint8_t> rgba((size_t)w * h * 4);
  NSVGrasterizer* rast = nsvgCreateRasterizer();
  nsvgRasterize(rast, svg, 0, 0, k, rgba.data(), w, h, w * 4);
  nsvgDeleteRasterizer(rast);
  nsvgDelete(svg);
  for (size_t i = 0; i < rgba.size(); i += 4) std::swap(rgba[i], rgba[i + 2]);  // RGBA to BGRA
  Image img = Upload(w, h, std::move(rgba));
  // Report the size the mockup drew it at, not the baked size.
  img.w /= k;
  img.h /= k;
  return img;
}

// Value noise summed over octaves, roughly like SVG feTurbulence fractalNoise. Returns 0..1.
struct Noise {
  uint32_t seed;
  float Hash(int x, int y) const {
    uint32_t h = (uint32_t)x * 374761393u + (uint32_t)y * 668265263u + seed * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return ((h ^ (h >> 16)) & 0xFFFF) / 65535.0f;
  }
  float Value(float x, float y) const {
    int xi = (int)std::floor(x), yi = (int)std::floor(y);
    float fx = x - xi, fy = y - yi;
    fx = fx * fx * (3 - 2 * fx);
    fy = fy * fy * (3 - 2 * fy);
    float a = Hash(xi, yi), b = Hash(xi + 1, yi), c = Hash(xi, yi + 1), d = Hash(xi + 1, yi + 1);
    return (a + (b - a) * fx) + ((c + (d - c) * fx) - (a + (b - a) * fx)) * fy;
  }
  float Fbm(float x, float y, float fx, float fy, int octaves) const {
    float sum = 0, amp = 1, norm = 0;
    for (int i = 0; i < octaves; ++i) {
      sum += Value(x * fx, y * fy) * amp;
      norm += amp;
      amp *= 0.5f;
      fx *= 2;
      fy *= 2;
    }
    return sum / norm;
  }
};

// One noise layer: colour plus alpha = gain * n + bias, as in the mockup's feColorMatrix.
void Layer(std::vector<float>& rgba, int w, int h, const Noise& n, float fx, float fy, int oct, float r, float g, float b, float gain, float bias) {
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      float a = std::clamp(gain * n.Fbm((float)x, (float)y, fx, fy, oct) + bias, 0.0f, 1.0f);
      float* p = &rgba[((size_t)y * w + x) * 4];
      // "over" blend onto what's there
      float outA = a + p[3] * (1 - a);
      if (outA > 0) {
        p[0] = (r * a + p[0] * p[3] * (1 - a)) / outA;
        p[1] = (g * a + p[1] * p[3] * (1 - a)) / outA;
        p[2] = (b * a + p[2] * p[3] * (1 - a)) / outA;
      }
      p[3] = outA;
    }
}

Image BakeNoise(int w, int h, std::initializer_list<void (*)(std::vector<float>&, int, int)> layers) {
  std::vector<float> f((size_t)w * h * 4, 0.0f);
  for (auto layer : layers) layer(f, w, h);
  std::vector<uint8_t> bgra((size_t)w * h * 4);
  for (size_t i = 0; i < (size_t)w * h; ++i) {
    bgra[i * 4 + 0] = (uint8_t)(std::clamp(f[i * 4 + 2], 0.0f, 1.0f) * 255);
    bgra[i * 4 + 1] = (uint8_t)(std::clamp(f[i * 4 + 1], 0.0f, 1.0f) * 255);
    bgra[i * 4 + 2] = (uint8_t)(std::clamp(f[i * 4 + 0], 0.0f, 1.0f) * 255);
    bgra[i * 4 + 3] = (uint8_t)(std::clamp(f[i * 4 + 3], 0.0f, 1.0f) * 255);
  }
  return Upload(w, h, std::move(bgra));
}

// ---------- Drawing helpers ----------

ImU32 Lerp(ImU32 a, ImU32 b, float t) {
  t = std::clamp(t, 0.0f, 1.0f);
  auto ch = [&](int shift) {
    float x = (float)((a >> shift) & 0xFF), y = (float)((b >> shift) & 0xFF);
    return (ImU32)(x + (y - x) * t + 0.5f) << shift;
  };
  return ch(IM_COL32_R_SHIFT) | ch(IM_COL32_G_SHIFT) | ch(IM_COL32_B_SHIFT) | ch(IM_COL32_A_SHIFT);
}

ImU32 At(std::initializer_list<Stop> stops, float t) {
  const Stop* prev = stops.begin();
  if (t <= prev->at) return prev->col;
  for (const Stop* s = stops.begin() + 1; s != stops.end(); ++s) {
    if (t <= s->at) return Lerp(prev->col, s->col, (t - prev->at) / std::max(1e-4f, s->at - prev->at));
    prev = s;
  }
  return prev->col;
}

ImU32 Alpha(ImU32 c, float a) {
  ImU32 alpha = (ImU32)(((c >> IM_COL32_A_SHIFT) & 0xFF) * std::clamp(a, 0.0f, 1.0f));
  return (c & ~IM_COL32_A_MASK) | (alpha << IM_COL32_A_SHIFT);
}

// Colour every vertex in a range by its height between y0 and y1, keeping each vertex's alpha.
void ShadeVertical(ImDrawList* dl, int from, int to, float y0, float y1, std::initializer_list<Stop> stops) {
  for (int i = from; i < to; ++i) {
    ImDrawVert& v = dl->VtxBuffer[i];
    ImU32 c = At(stops, (v.pos.y - y0) / std::max(1.0f, y1 - y0));
    v.col = (c & ~IM_COL32_A_MASK) | (v.col & IM_COL32_A_MASK);
  }
}

void Rotate(ImDrawList* dl, int from, int to, ImVec2 center, float radians) {
  float c = std::cos(radians), s = std::sin(radians);
  for (int i = from; i < to; ++i) {
    ImVec2 p = dl->VtxBuffer[i].pos - center;
    dl->VtxBuffer[i].pos = ImVec2(p.x * c - p.y * s, p.x * s + p.y * c) + center;
  }
}

// Parchment: an off-centre radial gradient plus a dark inner edge, on a grid so the colours are smooth.
void ParchmentFill(ImDrawList* dl, ImVec2 a, ImVec2 b, float s) {
  const int nx = 24, ny = 24;
  float w = b.x - a.x, h = b.y - a.y;
  float cx = w * 0.5f, cy = h * 0.42f;
  float rx = std::max(cx, w - cx) * 1.4142f, ry = std::max(cy, h - cy) * 1.4142f;
  auto colour = [&](float x, float y) {
    float d = std::sqrt(((x - cx) / rx) * ((x - cx) / rx) + ((y - cy) / ry) * ((y - cy) / ry));
    ImU32 base = At({{0.0f, IM_COL32(201, 188, 152, 255)}, {0.55f, IM_COL32(178, 162, 124, 255)}, {1.0f, IM_COL32(133, 117, 82, 255)}}, d);
    // inset 0 0 60px 10px rgba(55,45,25,.85)
    float edge = std::min(std::min(x, w - x), std::min(y, h - y)) / s;
    float shade = 0.85f * std::clamp(1.0f - (edge - 10.0f) / 60.0f, 0.0f, 1.0f);
    shade = shade * shade * (3 - 2 * (shade / 0.85f));
    return Lerp(base, IM_COL32(55, 45, 25, 255), std::clamp(shade, 0.0f, 0.85f));
  };
  ImVec2 uv = dl->_Data->TexUvWhitePixel;
  dl->PrimReserve(nx * ny * 6, (nx + 1) * (ny + 1));
  ImDrawIdx base = (ImDrawIdx)dl->_VtxCurrentIdx;
  for (int j = 0; j <= ny; ++j)
    for (int i = 0; i <= nx; ++i) {
      float x = w * i / nx, y = h * j / ny;
      dl->PrimWriteVtx(ImVec2(a.x + x, a.y + y), uv, colour(x, y));
    }
  for (int j = 0; j < ny; ++j)
    for (int i = 0; i < nx; ++i) {
      ImDrawIdx k = (ImDrawIdx)(base + j * (nx + 1) + i);
      dl->PrimWriteIdx(k);
      dl->PrimWriteIdx((ImDrawIdx)(k + 1));
      dl->PrimWriteIdx((ImDrawIdx)(k + nx + 2));
      dl->PrimWriteIdx(k);
      dl->PrimWriteIdx((ImDrawIdx)(k + nx + 2));
      dl->PrimWriteIdx((ImDrawIdx)(k + nx + 1));
    }
}

const Stop kSilver[] = {{0, IM_COL32(242, 244, 246, 255)}, {0.30f, IM_COL32(185, 190, 196, 255)}, {0.60f, IM_COL32(124, 131, 139, 255)},
                        {0.85f, IM_COL32(201, 206, 211, 255)}, {1, IM_COL32(91, 97, 104, 255)}};

}  // namespace

// ---------- Setup ----------

bool Create(IDirect3DDevice9* device) {
  g_device = device;
  ImGuiIO& io = ImGui::GetIO();
  ImFontConfig cfg;
  cfg.FontDataOwnedByAtlas = false;  // the data lives in our DLL's resources
  const void* data;
  DWORD size;
  if (Resource("font-body", data, size)) {
    g_bodyEm = EmFactor(data, size);
    g_body = io.Fonts->AddFontFromMemoryTTF(const_cast<void*>(data), (int)size, 18.0f, &cfg);
  }
  if (Resource("font-title", data, size)) {
    g_titleEm = EmFactor(data, size);
    g_title = io.Fonts->AddFontFromMemoryTTF(const_cast<void*>(data), (int)size, 46.0f, &cfg);
  }
  if (!g_body) g_body = io.Fonts->AddFontDefault();
  if (!g_title) g_title = g_body;
  io.FontDefault = g_body;

  const char* names[] = {"bolt", "clamp", "corner", "credit", "crest", "notch",
                         "tile-blu", "tile-cyn", "tile-gld", "tile-grn", "tile-gry", "tile-ora", "tile-pur", "tile-red",
                         "i-arrowoff", "i-bar", "i-box", "i-cap", "i-cool", "i-count", "i-dist", "i-eye", "i-heart", "i-home",
                         "i-jump", "i-line", "i-loot", "i-mana", "i-place", "i-ring", "i-run", "i-save", "i-skull", "i-star",
                         "i-sword", "i-text", "i-tower", "i-wall", "i-wave", "i-world", "i-xp"};
  int missing = 0;
  for (const char* n : names) {
    Image img = BakeSvg(n);
    if (!img) { ++missing; Log::Warn("Skin: art '%s' could not be loaded", n); }
    g_art[n] = img;
  }
  // Wood grain: long streaks. Parchment: fine specks over big soft blotches.
  g_art["grain"] = BakeNoise(512, 64, {[](std::vector<float>& f, int w, int h) {
    Layer(f, w, h, Noise{7}, 0.0045f, 0.27f, 3, 0.20f, 0.11f, 0.04f, 1.1f, -0.35f);
  }});
  g_art["parchment"] = BakeNoise(1024, 1024, {
      [](std::vector<float>& f, int w, int h) { Layer(f, w, h, Noise{11}, 0.012f, 0.012f, 4, 0.30f, 0.24f, 0.14f, 1.6f, -0.7f); },
      [](std::vector<float>& f, int w, int h) { Layer(f, w, h, Noise{3}, 0.9f, 0.9f, 2, 0.25f, 0.19f, 0.10f, 0.9f, -0.3f); }});
  Log::Info("Skin: fonts %s, %d of %d art pieces loaded, em %.2f/%.2f", g_body ? "ok" : "missing",
            (int)(sizeof names / sizeof *names) - missing, (int)(sizeof names / sizeof *names), g_bodyEm, g_titleEm);
  return true;
}

void Destroy() {
  for (auto* t : g_textures) t->Release();
  g_textures.clear();
  g_art.clear();
  g_device = nullptr;
}

ImFont* BodyFont() { return g_body; }
ImFont* TitleFont() { return g_title; }

const Image& Art(const char* name) {
  auto it = g_art.find(name);
  return it == g_art.end() ? g_missing : it->second;
}

// ---------- Basic shapes ----------

void Gradient(ImDrawList* dl, ImVec2 a, ImVec2 b, float rounding, std::initializer_list<Stop> stops, bool vertical) {
  float len = vertical ? b.y - a.y : b.x - a.x;
  float across = vertical ? b.x - a.x : b.y - a.y;
  if (len <= 0 || across <= 0) return;
  float r = std::min(rounding, std::min(len, across) * 0.5f);

  // Cut the shape into slabs at every colour stop and along the rounded ends.
  std::vector<float> cuts = {0, len};
  for (const Stop& s : stops) cuts.push_back(std::clamp(s.at * len, 0.0f, len));
  const int arcSteps = 6;
  for (int i = 1; i < arcSteps; ++i) {
    cuts.push_back(r * i / arcSteps);
    cuts.push_back(len - r * i / arcSteps);
  }
  std::sort(cuts.begin(), cuts.end());
  cuts.erase(std::unique(cuts.begin(), cuts.end(), [](float x, float y) { return std::fabs(x - y) < 0.01f; }), cuts.end());

  auto inset = [&](float t) {
    float d = t < r ? r - t : (t > len - r ? t - (len - r) : 0.0f);
    return r - std::sqrt(std::max(0.0f, r * r - d * d));
  };
  ImVec2 uv = dl->_Data->TexUvWhitePixel;
  for (size_t i = 0; i + 1 < cuts.size(); ++i) {
    float t0 = cuts[i], t1 = cuts[i + 1], i0 = inset(t0), i1 = inset(t1);
    ImU32 c0 = At(stops, t0 / len), c1 = At(stops, t1 / len);
    ImVec2 p[4];
    if (vertical) {
      p[0] = {a.x + i0, a.y + t0}; p[1] = {b.x - i0, a.y + t0}; p[2] = {b.x - i1, a.y + t1}; p[3] = {a.x + i1, a.y + t1};
    } else {
      p[0] = {a.x + t0, a.y + i0}; p[1] = {a.x + t0, b.y - i0}; p[2] = {a.x + t1, b.y - i1}; p[3] = {a.x + t1, a.y + i1};
    }
    dl->PrimReserve(6, 4);
    ImDrawIdx k = (ImDrawIdx)dl->_VtxCurrentIdx;
    dl->PrimWriteIdx(k); dl->PrimWriteIdx((ImDrawIdx)(k + 1)); dl->PrimWriteIdx((ImDrawIdx)(k + 2));
    dl->PrimWriteIdx(k); dl->PrimWriteIdx((ImDrawIdx)(k + 2)); dl->PrimWriteIdx((ImDrawIdx)(k + 3));
    dl->PrimWriteVtx(p[0], uv, c0); dl->PrimWriteVtx(p[1], uv, c0);
    dl->PrimWriteVtx(p[2], uv, c1); dl->PrimWriteVtx(p[3], uv, c1);
  }
}

void Rings(ImDrawList* dl, ImVec2 a, ImVec2 b, float rounding, std::initializer_list<Ring> rings, float s) {
  // Widest first, so each narrower ring sits on top of the one outside it.
  for (auto it = std::rbegin(rings); it != std::rend(rings); ++it) {
    float e = it->spread * s;
    dl->AddRectFilled(a - ImVec2(e, e), b + ImVec2(e, e), it->col, rounding + e);
  }
}

void SoftShadow(ImDrawList* dl, ImVec2 a, ImVec2 b, float rounding, float offsetY, float blur, ImU32 col, float s) {
  const int steps = 6;
  for (int i = steps; i >= 1; --i) {
    float e = blur * s * i / steps * 0.6f;
    ImVec2 off(0, offsetY * s);
    dl->AddRectFilled(a + off - ImVec2(e, e), b + off + ImVec2(e, e), Alpha(col, 1.0f / steps), rounding + e);
  }
}

void Glow(ImDrawList* dl, ImVec2 a, ImVec2 b, float rounding, float spread, ImU32 col, float s) {
  const int steps = 5;
  for (int i = steps; i >= 1; --i) {
    float e = spread * s * i / steps;
    dl->AddRectFilled(a - ImVec2(e, e), b + ImVec2(e, e), Alpha(col, 1.4f / steps), rounding + e);
  }
}

// ---------- Text ----------

float BodyPx(float css, float s) { return css * s * g_bodyEm; }

ImVec2 TextSize(ImFont* font, float size, const char* text, float s) {
  float em = font == g_title ? g_titleEm : g_bodyEm;
  return font->CalcTextSizeA(size * s * em, FLT_MAX, 0, text);
}

void Text(ImDrawList* dl, ImFont* font, float size, ImVec2 pos, ImU32 col, const char* text, float s, float outline) {
  float em = font == g_title ? g_titleEm : g_bodyEm;
  float px = size * s * em, o = outline * s;
  pos = ImFloor(pos);
  if (o > 0) {
    // Soft drop shadow, then the outline in eight directions, then the fill.
    ImU32 shadow = IM_COL32(0, 0, 0, 70);
    for (float dx : {-o, o}) dl->AddText(font, px, pos + ImVec2(dx, o + 1.5f * s), shadow, text);
    const ImVec2 dirs[] = {{-1, -1}, {0, -1}, {1, -1}, {-1, 0}, {1, 0}, {-1, 1}, {0, 1}, {1, 1}};
    for (const ImVec2& d : dirs) dl->AddText(font, px, pos + d * o, Col::Ink, text);
  }
  dl->AddText(font, px, pos, col, text);
}

// ---------- Menu pieces ----------

void Panel(ImDrawList* dl, ImVec2 a, ImVec2 b, float s, bool compact) {
  SoftShadow(dl, a, b, 14 * s, 12, 30, IM_COL32(0, 0, 0, 190), s);
  Rings(dl, a, b, 14 * s, {{2, IM_COL32(27, 29, 32, 255)}}, s);
  Gradient(dl, a, b, 14 * s, {kSilver[0], kSilver[1], kSilver[2], kSilver[3], kSilver[4]});

  ImVec2 pa = a + ImVec2(7, 7) * s, pb = b - ImVec2(7, 7) * s;
  dl->AddRectFilled(pa - ImVec2(3, 3) * s, pb + ImVec2(3, 3) * s, IM_COL32(38, 40, 43, 255), 11 * s);
  ParchmentFill(dl, pa, pb, s);
  if (const Image& p = Art("parchment")) {
    ImVec2 uv1(std::min(1.0f, (pb.x - pa.x) / p.w), std::min(1.0f, (pb.y - pa.y) / p.h));
    dl->AddImageRounded(p.id, pa, pb, ImVec2(0, 0), uv1, IM_COL32_WHITE, 9 * s);
  }
  dl->AddRect(pa, pb, IM_COL32(255, 255, 255, 30), 9 * s, 0, 2 * s);

  // Same cap on every corner, mirrored, and one clamp on each side.
  float cs = (compact ? 40.0f : 58.0f) * s, co = (compact ? 9.0f : 12.0f) * s;
  if (const Image& c = Art("corner")) {
    dl->AddImage(c.id, ImVec2(a.x - co, a.y - co), ImVec2(a.x - co + cs, a.y - co + cs), ImVec2(0, 0), ImVec2(1, 1));
    dl->AddImage(c.id, ImVec2(b.x + co - cs, a.y - co), ImVec2(b.x + co, a.y - co + cs), ImVec2(1, 0), ImVec2(0, 1));
    dl->AddImage(c.id, ImVec2(a.x - co, b.y + co - cs), ImVec2(a.x - co + cs, b.y + co), ImVec2(0, 1), ImVec2(1, 0));
    dl->AddImage(c.id, ImVec2(b.x + co - cs, b.y + co - cs), ImVec2(b.x + co, b.y + co), ImVec2(1, 1), ImVec2(0, 0));
  }
  if (const Image& c = Art("clamp")) {
    float my = (a.y + b.y) * 0.5f, w = 22 * s, h = 76 * s;
    dl->AddImage(c.id, ImVec2(a.x - 8 * s, my - h / 2), ImVec2(a.x - 8 * s + w, my + h / 2));
    dl->AddImage(c.id, ImVec2(b.x + 8 * s - w, my - h / 2), ImVec2(b.x + 8 * s, my + h / 2));
  }
}

void Plank(ImDrawList* dl, ImVec2 a, ImVec2 b, float s) {
  SoftShadow(dl, a, b, 6 * s, 5, 10, IM_COL32(0, 0, 0, 150), s);
  Rings(dl, a, b, 6 * s, {{3, IM_COL32(29, 19, 10, 255)}}, s);
  Gradient(dl, a, b, 6 * s, {{0, IM_COL32(168, 116, 63, 255)}, {0.35f, IM_COL32(138, 90, 46, 255)}, {0.70f, IM_COL32(109, 66, 32, 255)}, {1, IM_COL32(74, 43, 18, 255)}});
  if (const Image& g = Art("grain")) dl->AddImageRounded(g.id, a, b, ImVec2(0, 0), ImVec2(std::min(1.0f, (b.x - a.x) / (400 * s)), 1), IM_COL32_WHITE, 6 * s);
  dl->AddLine(ImVec2(a.x + 4 * s, a.y + 1 * s), ImVec2(b.x - 4 * s, a.y + 1 * s), IM_COL32(255, 220, 170, 90), 2 * s);
  dl->AddLine(ImVec2(a.x + 4 * s, b.y - 1.5f * s), ImVec2(b.x - 4 * s, b.y - 1.5f * s), IM_COL32(0, 0, 0, 100), 3 * s);

  // Silver end clamps with a bolt on each.
  for (int side = 0; side < 2; ++side) {
    float x0 = side == 0 ? a.x - 4 * s : b.x + 4 * s - 22 * s;
    ImVec2 ca(x0, a.y - 6 * s), cb(x0 + 22 * s, b.y + 6 * s);
    Rings(dl, ca, cb, 4 * s, {{2, IM_COL32(27, 29, 32, 255)}}, s);
    Gradient(dl, ca, cb, 4 * s, {{0, IM_COL32(91, 97, 104, 255)}, {0.15f, IM_COL32(201, 206, 211, 255)}, {0.30f, IM_COL32(238, 241, 243, 255)},
                                 {0.60f, IM_COL32(138, 144, 151, 255)}, {0.85f, IM_COL32(195, 200, 205, 255)}, {1, IM_COL32(76, 82, 88, 255)}}, false);
    dl->AddRect(ca + ImVec2(1, 1) * s, cb - ImVec2(1, 1) * s, IM_COL32(255, 255, 255, 64), 4 * s, 0, 2 * s);
    if (const Image& bolt = Art("bolt")) {
      float cx = side == 0 ? a.x + 7.5f * s : b.x - 7.5f * s, cy = (a.y + b.y) * 0.5f, r = 4.5f * s;
      dl->AddImage(bolt.id, ImVec2(cx - r, cy - r), ImVec2(cx + r, cy + r));
    }
  }
}

void TitlePlate(ImDrawList* dl, ImVec2 a, ImVec2 b, float s) {
  Rings(dl, a, b, 6 * s, {{2, IM_COL32(14, 14, 13, 255)}, {4, IM_COL32(184, 189, 195, 255)}, {6, IM_COL32(51, 54, 58, 255)}}, s);
  Gradient(dl, a, b, 6 * s, {{0, IM_COL32(69, 67, 63, 255)}, {1, IM_COL32(28, 27, 25, 255)}});
  dl->AddRectFilledMultiColor(a, ImVec2(b.x, a.y + 6 * s), IM_COL32(0, 0, 0, 150), IM_COL32(0, 0, 0, 150), IM_COL32(0, 0, 0, 0), IM_COL32(0, 0, 0, 0));
}

// A ^ before a letter draws it large, like the mockup's capitals: "^Tavern^keep".
namespace {
struct TitlePiece {
  std::string text;
  bool big;
};
std::vector<TitlePiece> SplitTitle(const char* text) {
  std::vector<TitlePiece> out;
  for (const char* p = text; *p;) {
    if (*p == '^' && p[1]) {
      out.push_back({std::string(1, p[1]), true});
      p += 2;
    } else {
      if (out.empty() || out.back().big) out.push_back({"", false});
      out.back().text += *p++;
    }
  }
  return out;
}
}  // namespace

float BrandTitleWidth(float s, const char* text) {
  float w = 0;
  for (auto& piece : SplitTitle(text)) w += g_title->CalcTextSizeA((piece.big ? 60 : 46) * s * g_titleEm, FLT_MAX, 0, piece.text.c_str()).x;
  return w;
}

void BrandTitle(ImDrawList* dl, ImVec2 leftMid, float s, const char* text) {
  auto pieces = SplitTitle(text);
  float bigPx = 60 * s * g_titleEm, smallPx = 46 * s * g_titleEm;
  ImFontBaked* bigBaked = g_title->GetFontBaked(bigPx);
  ImFontBaked* smallBaked = g_title->GetFontBaked(smallPx);
  float baseline = leftMid.y + smallPx * 0.32f;
  float width = BrandTitleWidth(s, text);
  ImVec2 center(leftMid.x + width * 0.5f, leftMid.y);

  // Warm glow under the letters.
  dl->AddEllipseFilled(ImVec2(center.x, baseline + 8 * s), ImVec2(width * 0.42f, 9 * s), IM_COL32(255, 200, 90, 60));

  int first = dl->VtxBuffer.Size;
  auto pass = [&](ImVec2 off, ImU32 col) {
    float x = leftMid.x;
    for (auto& piece : pieces) {
      float px = piece.big ? bigPx : smallPx;
      float asc = piece.big ? bigBaked->Ascent : smallBaked->Ascent;
      dl->AddText(g_title, px, ImVec2(x, baseline - asc) + off, col, piece.text.c_str());
      x += g_title->CalcTextSizeA(px, FLT_MAX, 0, piece.text.c_str()).x;
    }
  };
  float o = 2.5f * s;
  pass(ImVec2(0, 5 * s), IM_COL32(0, 0, 0, 130));
  for (float r : {o, o * 0.6f})
    for (ImVec2 d : {ImVec2(-1, -1), ImVec2(0, -1), ImVec2(1, -1), ImVec2(-1, 0), ImVec2(1, 0), ImVec2(-1, 1), ImVec2(0, 1), ImVec2(1, 1)})
      pass(d * r, IM_COL32(26, 12, 4, 255));
  int fill = dl->VtxBuffer.Size;
  pass(ImVec2(0, 0), IM_COL32_WHITE);
  float top = baseline - bigBaked->Ascent * 0.8f, bottom = baseline + 2 * s;
  ShadeVertical(dl, fill, dl->VtxBuffer.Size, top, bottom,
                {{0, IM_COL32(255, 247, 226, 255)}, {0.38f, IM_COL32(255, 217, 160, 255)}, {0.70f, IM_COL32(255, 154, 74, 255)}, {1, IM_COL32(224, 86, 42, 255)}});
  Rotate(dl, first, dl->VtxBuffer.Size, center, -2.0f * 3.14159265f / 180.0f);
}

void PortraitRing(ImDrawList* dl, ImVec2 c, float s) {
  float R = 64 * s, r = R - 11 * s;
  dl->AddCircleFilled(c + ImVec2(0, 6 * s), R + 6 * s, IM_COL32(0, 0, 0, 90));
  dl->AddCircleFilled(c, R + 3 * s, IM_COL32(27, 29, 32, 255), 64);
  // Conic silver: four light and four dark bands going round from the top.
  const ImU32 band[] = {IM_COL32(238, 241, 243, 255), IM_COL32(124, 131, 139, 255), IM_COL32(227, 230, 233, 255), IM_COL32(106, 112, 120, 255)};
  const int n = 96;
  ImVec2 uv = dl->_Data->TexUvWhitePixel;
  for (int i = 0; i < n; ++i) {
    auto colourAt = [&](int k) {
      float t = (float)k / n * 8.0f;
      int idx = (int)t;
      return Lerp(band[idx % 4], band[(idx + 1) % 4], t - idx);
    };
    float a0 = -1.5707963f + 6.2831853f * i / n, a1 = -1.5707963f + 6.2831853f * (i + 1) / n;
    ImVec2 o0 = c + ImVec2(std::cos(a0), std::sin(a0)) * R, o1 = c + ImVec2(std::cos(a1), std::sin(a1)) * R;
    ImVec2 i0 = c + ImVec2(std::cos(a0), std::sin(a0)) * (r - 1), i1 = c + ImVec2(std::cos(a1), std::sin(a1)) * (r - 1);
    ImU32 c0 = colourAt(i), c1 = colourAt(i + 1);
    dl->PrimReserve(6, 4);
    ImDrawIdx k = (ImDrawIdx)dl->_VtxCurrentIdx;
    dl->PrimWriteIdx(k); dl->PrimWriteIdx((ImDrawIdx)(k + 1)); dl->PrimWriteIdx((ImDrawIdx)(k + 2));
    dl->PrimWriteIdx(k); dl->PrimWriteIdx((ImDrawIdx)(k + 2)); dl->PrimWriteIdx((ImDrawIdx)(k + 3));
    dl->PrimWriteVtx(o0, uv, c0); dl->PrimWriteVtx(o1, uv, c1); dl->PrimWriteVtx(i1, uv, c1); dl->PrimWriteVtx(i0, uv, c0);
  }
  if (const Image& crest = Art("crest")) dl->AddImageRounded(crest.id, c - ImVec2(r, r), c + ImVec2(r, r), ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, r);
  dl->AddCircle(c, r + 1.5f * s, IM_COL32(27, 29, 32, 255), 64, 3 * s);
  dl->AddCircle(c, r - 4 * s, IM_COL32(0, 0, 0, 80), 64, 6 * s);
  if (const Image& notch = Art("notch")) {
    float h = 12 * s;
    for (ImVec2 d : {ImVec2(0, -R + 2 * s), ImVec2(0, R - 2 * s), ImVec2(-R + 2 * s, 0), ImVec2(R - 2 * s, 0)})
      dl->AddImage(notch.id, c + d - ImVec2(h, h), c + d + ImVec2(h, h));
  }
}

void Tile(ImDrawList* dl, ImVec2 a, float size, const char* colour, const char* icon, bool on, bool greyed, float s) {
  float sz = size * s, k = size / 44.0f, round = 7 * k * s;
  ImVec2 b = a + ImVec2(sz, sz);
  if (on && !greyed) {
    Glow(dl, a, b, round, 7 * k + 3, IM_COL32(110, 255, 60, 120), s);
    Rings(dl, a, b, round, {{2, IM_COL32(15, 58, 5, 255)}, {4, IM_COL32(109, 255, 58, 255)}, {5, IM_COL32(15, 58, 5, 255)}}, s);
  } else {
    Rings(dl, a, b, round, {{2, IM_COL32(18, 18, 18, 255)}, {4, IM_COL32(107, 112, 119, 255)}, {5, IM_COL32(18, 18, 18, 255)}}, s);
  }
  std::string face = std::string("tile-") + (greyed ? "gry" : colour);
  if (const Image& f = Art(face.c_str())) dl->AddImageRounded(f.id, a, b, ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, round);
  if (const Image& ic = Art(icon)) {
    float is = 30 * k * s;
    ImVec2 c = (a + b) * 0.5f;
    dl->AddImage(ic.id, c - ImVec2(is, is) * 0.5f, c + ImVec2(is, is) * 0.5f);
  }
  if (greyed) dl->AddRectFilled(a, b, IM_COL32(0, 0, 0, 77), round);
}

void OButton(ImDrawList* dl, ImVec2 c, float size, bool on, float s) {
  float r = size * 0.5f * s, k = r / 14.0f;
  dl->AddCircleFilled(c + ImVec2(0, 2 * s), r, IM_COL32(0, 0, 0, 150), 32);
  ImU32 dark = on ? IM_COL32(15, 58, 5, 255) : IM_COL32(18, 18, 18, 255);
  ImU32 light = on ? IM_COL32(109, 255, 58, 255) : IM_COL32(232, 232, 232, 255);
  ImU32 core = on ? IM_COL32(200, 255, 154, 255) : IM_COL32(255, 255, 255, 255);
  dl->AddCircleFilled(c, 14.0f * k, dark, 32);
  dl->AddCircleFilled(c, 11.5f * k, light, 32);
  dl->AddCircleFilled(c, 8.5f * k, dark, 32);
  dl->AddCircleFilled(c, 4.5f * k, core, 32);
}

void Plate(ImDrawList* dl, ImVec2 a, ImVec2 b, float s) {
  Rings(dl, a, b, 10 * s, {{2, IM_COL32(13, 13, 12, 255)}, {4, IM_COL32(154, 160, 166, 255)}, {5, IM_COL32(42, 44, 47, 255)}}, s);
  Gradient(dl, a, b, 10 * s, {{0, IM_COL32(59, 58, 55, 255)}, {1, IM_COL32(27, 26, 24, 255)}});
  dl->AddRectFilledMultiColor(a + ImVec2(3 * s, 0), ImVec2(b.x - 3 * s, a.y + 4 * s), IM_COL32(0, 0, 0, 160), IM_COL32(0, 0, 0, 160), IM_COL32(0, 0, 0, 0), IM_COL32(0, 0, 0, 0));
}

float DrawBadge(ImDrawList* dl, ImVec2 rightMid, Badge kind, float s, const char* custom) {
  const char* text = "Local";
  ImU32 top = IM_COL32(236, 231, 218, 255), bottom = IM_COL32(167, 159, 138, 255);
  switch (kind) {
    case Badge::Host: text = "Host"; top = IM_COL32(255, 232, 154, 255); bottom = IM_COL32(212, 163, 48, 255); break;
    case Badge::ServerCall: text = "Server call"; top = IM_COL32(180, 248, 255, 255); bottom = IM_COL32(63, 180, 207, 255); break;
    case Badge::HostHelps: text = "Host helps"; top = IM_COL32(230, 202, 255, 255); bottom = IM_COL32(154, 102, 214, 255); break;
    case Badge::Local: break;
  }
  if (custom) text = custom;
  ImVec2 ts = TextSize(g_body, 13, text, s);
  float w = ts.x + 18 * s, h = ts.y + 4 * s;
  ImVec2 a(rightMid.x - w, rightMid.y - h / 2), b(rightMid.x, rightMid.y + h / 2);
  Rings(dl, a, b, 7 * s, {{2, IM_COL32(17, 17, 17, 255)}}, s);
  Gradient(dl, a, b, 7 * s, {{0, top}, {1, bottom}});
  dl->AddText(g_body, BodyPx(13, s), ImVec2(a.x + 9 * s, a.y + 2 * s), IM_COL32(17, 17, 17, 255), text);
  return w;
}

void ButtonFace(ImDrawList* dl, ImVec2 a, ImVec2 b, bool gold, bool hovered, float s) {
  SoftShadow(dl, a, b, 16 * s, 6, 10, IM_COL32(0, 0, 0, 150), s);
  if (gold) {
    Glow(dl, a, b, 16 * s, 16, IM_COL32(255, 205, 80, 90), s);
    Rings(dl, a, b, 16 * s, {{2, IM_COL32(26, 20, 4, 255)}, {5, IM_COL32(230, 190, 74, 255)}, {7, IM_COL32(90, 66, 12, 255)}}, s);
    Gradient(dl, a, b, 16 * s, {{0, IM_COL32(79, 74, 42, 255)}, {0.55f, IM_COL32(43, 40, 20, 255)}, {1, IM_COL32(29, 26, 12, 255)}});
  } else {
    Rings(dl, a, b, 16 * s, {{2, IM_COL32(13, 13, 12, 255)}, {5, IM_COL32(169, 174, 180, 255)}, {7, IM_COL32(44, 47, 51, 255)}}, s);
    Gradient(dl, a, b, 16 * s, {{0, IM_COL32(74, 72, 68, 255)}, {0.55f, IM_COL32(38, 37, 34, 255)}, {1, IM_COL32(26, 25, 23, 255)}});
  }
  // Wooden end blocks.
  for (int side = 0; side < 2; ++side) {
    float x0 = side == 0 ? a.x + 8 * s : b.x - 26 * s;
    ImVec2 ea(x0, a.y + 8 * s), eb(x0 + 18 * s, b.y - 8 * s);
    Rings(dl, ea, eb, 5 * s, {{2, IM_COL32(27, 18, 10, 255)}}, s);
    Gradient(dl, ea, eb, 5 * s, {{0, IM_COL32(74, 43, 18, 255)}, {0.5f, IM_COL32(154, 106, 56, 255)}, {1, IM_COL32(74, 43, 18, 255)}}, false);
    if (const Image& g = Art("grain")) dl->AddImageRounded(g.id, ea, eb, ImVec2(0, 0), ImVec2(0.1f, 1), IM_COL32_WHITE, 5 * s);
  }
  if (hovered) dl->AddRectFilled(a, b, IM_COL32(255, 255, 255, 22), 16 * s);
}

float LabelWidth(const char* text, float s) { return TextSize(g_body, 18, text, s).x + 24 * s; }

void Label(ImDrawList* dl, ImVec2 pos, const char* text, float s) {
  ImVec2 ts = TextSize(g_body, 18, text, s);
  ImVec2 b = pos + ImVec2(ts.x + 24 * s, ts.y + 5 * s);
  Rings(dl, pos, b, 5 * s, {{2, IM_COL32(60, 49, 29, 255)}}, s);
  Gradient(dl, pos, b, 5 * s, {{0, IM_COL32(203, 185, 142, 255)}, {1, IM_COL32(150, 131, 86, 255)}});
  dl->AddLine(pos + ImVec2(4 * s, 1 * s), ImVec2(b.x - 4 * s, pos.y + 1 * s), IM_COL32(255, 255, 255, 100), 1 * s);
  Text(dl, g_body, 18, pos + ImVec2(12 * s, 3 * s), Col::White, text, s);
}

void DetailsBox(ImDrawList* dl, ImVec2 a, ImVec2 b, float s) {
  Rings(dl, a, b, 10 * s, {{2, IM_COL32(13, 13, 12, 255)}, {4, IM_COL32(141, 138, 130, 255)}}, s);
  Gradient(dl, a, b, 10 * s, {{0, IM_COL32(38, 30, 18, 219)}, {1, IM_COL32(24, 18, 10, 230)}});
}

void Credit(ImDrawList* dl, ImVec2 topCenter, float s) {
  static const Image none{};
  const Image& img = Brand::ShowLogo ? Art("credit") : none;
  // Without the logo the plate holds the credit as text. It's plain ASCII, so a narrow copy is enough.
  static const std::string text(std::begin(Brand::Credit), std::end(Brand::Credit) - 1);
  float ih = 24 * s, iw = img ? ih * img.w / img.h : TextSize(g_body, 18, text.c_str(), s).x;
  float w = iw + 36 * s, h = 38 * s;
  ImVec2 a(topCenter.x - w / 2, topCenter.y), b(topCenter.x + w / 2, topCenter.y + h);
  SoftShadow(dl, a, b, 10 * s, 6, 10, IM_COL32(0, 0, 0, 150), s);
  Rings(dl, a, b, 10 * s, {{2, IM_COL32(13, 13, 12, 255)}, {4, IM_COL32(169, 174, 180, 255)}, {6, IM_COL32(44, 47, 51, 255)}}, s);
  Gradient(dl, a, b, 10 * s, {{0, IM_COL32(43, 42, 39, 255)}, {1, IM_COL32(18, 17, 16, 255)}});
  if (img) dl->AddImage(img.id, ImVec2(topCenter.x - iw / 2, a.y + 7 * s), ImVec2(topCenter.x + iw / 2, a.y + 7 * s + ih));
  else Text(dl, g_body, 18, ImVec2(topCenter.x - iw / 2, a.y + 8 * s), IM_COL32(254, 15, 36, 255), text.c_str(), s);
}

void Arrow(ImDrawList* dl, ImVec2 c, bool left, float s) {
  float w = 17 * s, h = 12 * s;
  ImVec2 tip = left ? c - ImVec2(w / 2, 0) : c + ImVec2(w / 2, 0);
  ImVec2 b0 = left ? c + ImVec2(w / 2, -h) : c - ImVec2(w / 2, h);
  ImVec2 b1 = left ? c + ImVec2(w / 2, h) : c + ImVec2(-w / 2, h);
  dl->AddTriangleFilled(tip + ImVec2(0, 1 * s), b0 + ImVec2(0, 1 * s), b1 + ImVec2(0, 1 * s), IM_COL32(0, 0, 0, 255));
  dl->AddTriangleFilled(tip, b0, b1, IM_COL32(192, 64, 47, 255));
  dl->AddTriangle(tip, b0, b1, IM_COL32(0, 0, 0, 255), 1 * s);
}

}  // namespace Skin
