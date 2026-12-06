#include "render/Icons.h"

#include <d3d9.h>
#include <windows.h>

#include <unordered_map>

#include "core/Log.h"
#include "render/Skin.h"
#include "ue3/Layout.h"
#include "ue3/Mem.h"
#include "ue3/Prop.h"
#include "ue3/World.h"

namespace Icons {
namespace {

using UE3::Obj;

struct Held {
  IDirect3DTexture9* tex = nullptr;
  ULONGLONG checked = 0;
};
std::unordered_map<Obj, Held> g_held;

// Every IDirect3DTexture9 in the process shares one vtable. Our own skin textures are
// IDirect3DTexture9 too, so theirs tells us what to look for inside the game's texture resource.
uintptr_t TextureVtable() {
  static uintptr_t vt = 0;
  if (!vt) {
    const Skin::Image& img = Skin::Art("corner");
    if (img) vt = Mem::Get<uintptr_t>((uintptr_t)img.id);
  }
  return vt;
}

bool IsD3DTexture(uintptr_t p, uintptr_t vt) { return p && (p & 3) == 0 && Mem::Get<uintptr_t>(p) == vt; }

// UTexture.Resource points at the engine's render resource. Somewhere in it, directly or one
// pointer further, sits the IDirect3DTexture9. Scan for the vtable rather than trusting an offset.
IDirect3DTexture9* FindD3D(Obj texture) {
  static UE3::Prop resource("Texture", "Resource");
  uintptr_t vt = TextureVtable();
  uintptr_t res = resource.Get<uint32_t>(texture);
  if (!vt || !res) return nullptr;
  uint32_t words[48] = {};
  if (!Mem::Read(res, words, sizeof words)) return nullptr;
  for (uint32_t w : words)
    if (IsD3DTexture(w, vt)) return reinterpret_cast<IDirect3DTexture9*>(w);
  for (uint32_t w : words) {
    if (!w || (w & 3)) continue;
    uint32_t inner[16] = {};
    if (!Mem::Read(w, inner, sizeof inner)) continue;
    for (uint32_t x : inner)
      if (IsD3DTexture(x, vt)) return reinterpret_cast<IDirect3DTexture9*>(x);
  }
  return nullptr;
}

}  // namespace

Obj TextureOf(Obj surface) {
  static Obj texture2D = UE3::Find("Texture2D", "Class", "Engine");
  static Obj mic = UE3::Find("MaterialInstanceConstant", "Class", "Engine");
  static UE3::Prop params("MaterialInstanceConstant", "TextureParameterValues"), parent("MaterialInstance", "Parent");
  for (int depth = 0; surface && depth < 4; ++depth) {
    if (UE3::World::IsA(surface, texture2D)) return surface;
    if (!UE3::World::IsA(surface, mic)) return 0;
    // TextureParameterValues is an array of { name, texture, guid } (28 bytes) in this build,
    // { name, texture } (12) in older ones. Take the first entry that is a real texture.
    struct { uint32_t data; int32_t num, max; } arr{};
    if (Mem::Read(surface + params.Offset(), arr) && arr.data && arr.num > 0 && arr.num < 64) {
      for (int stride : {28, 12})
        for (int i = 0; i < arr.num; ++i) {
          Obj t = Mem::Get<uint32_t>(arr.data + i * stride + 8);
          if (t && UE3::World::IsA(t, texture2D)) return t;
        }
    }
    surface = parent.Get<uint32_t>(surface);
  }
  return 0;
}

ImTextureID Get(Obj texture) {
  if (!texture) return ImTextureID_Invalid;
  ULONGLONG now = GetTickCount64();
  Held& h = g_held[texture];
  // A found picture is rechecked now and then in case the game swapped it. A missing one is
  // checked more often, since it may still be loading. Each check reads through game pointers.
  if (now - h.checked > (h.tex ? 20000u : 3000u)) {
    h.checked = now;
    IDirect3DTexture9* found = FindD3D(texture);
    if (found != h.tex) {
      // Hold a reference so the picture can't be freed while we still draw it.
      if (found) found->AddRef();
      if (h.tex) h.tex->Release();
      h.tex = found;
    }
  }
  return h.tex ? (ImTextureID)h.tex : ImTextureID_Invalid;
}

void Clear() {
  for (auto& [obj, h] : g_held)
    if (h.tex) h.tex->Release();
  g_held.clear();
}

}  // namespace Icons
