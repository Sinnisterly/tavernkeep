#include "core/Config.h"

#include <windows.h>

#include <cstdio>
#include <cwchar>
#include <string>

#include "core/Log.h"
#include "core/Paths.h"

namespace Config {
namespace {

Values g_values;

std::wstring File() { return Paths::DataDir() + L"\\Tavernkeep.ini"; }

int ReadInt(const wchar_t* section, const wchar_t* key, int fallback) {
  return (int)GetPrivateProfileIntW(section, key, fallback, File().c_str());
}

float ReadFloat(const wchar_t* section, const wchar_t* key, float fallback) {
  wchar_t buf[32]{};
  GetPrivateProfileStringW(section, key, L"", buf, 32, File().c_str());
  return buf[0] ? (float)_wtof(buf) : fallback;
}

void WriteInt(const wchar_t* section, const wchar_t* key, int v) {
  WritePrivateProfileStringW(section, key, std::to_wstring(v).c_str(), File().c_str());
}

void WriteFloat(const wchar_t* section, const wchar_t* key, float v) {
  wchar_t buf[32];
  swprintf(buf, 32, L"%.2f", v);
  WritePrivateProfileStringW(section, key, buf, File().c_str());
}

}  // namespace

void Load() {
  Values d;
  g_values.menuKey = ReadInt(L"Menu", L"Key", d.menuKey);
  g_values.menuScale = ReadFloat(L"Menu", L"Scale", d.menuScale);
  g_values.warningSeen = ReadInt(L"Menu", L"WarningSeen", 0) != 0;
  g_values.dumpClasses = ReadInt(L"Debug", L"DumpClasses", 0) != 0;
  g_values.rememberRows = ReadInt(L"Menu", L"RememberRows", 0) != 0;
  g_values.allyKey = ReadInt(L"Keys", L"Ally", 0);
  g_values.spawnKey = ReadInt(L"Keys", L"Spawn", 0);
  if (g_values.allyKey < 0 || g_values.allyKey > 0xFE) g_values.allyKey = 0;
  if (g_values.spawnKey < 0 || g_values.spawnKey > 0xFE) g_values.spawnKey = 0;
  if (g_values.menuScale < 0.5f || g_values.menuScale > 2.0f) g_values.menuScale = d.menuScale;
  if (g_values.menuKey <= 0 || g_values.menuKey > 0xFE) g_values.menuKey = d.menuKey;
  Log::Info("Settings: menu key 0x%X, scale %.2f, warning seen %d", g_values.menuKey, g_values.menuScale, g_values.warningSeen);
}

void Save() {
  WriteInt(L"Menu", L"Key", g_values.menuKey);
  WriteFloat(L"Menu", L"Scale", g_values.menuScale);
  WriteInt(L"Menu", L"WarningSeen", g_values.warningSeen ? 1 : 0);
  WriteInt(L"Debug", L"DumpClasses", g_values.dumpClasses ? 1 : 0);
  WriteInt(L"Menu", L"RememberRows", g_values.rememberRows ? 1 : 0);
  WriteInt(L"Keys", L"Ally", g_values.allyKey);
  WriteInt(L"Keys", L"Spawn", g_values.spawnKey);
}

std::string ReadText(const wchar_t* section, const std::wstring& key) {
  wchar_t buf[256]{};
  GetPrivateProfileStringW(section, key.c_str(), L"", buf, 256, File().c_str());
  std::string out;
  for (const wchar_t* c = buf; *c; ++c) out += (char)*c;  // the values are plain numbers
  return out;
}

void WriteText(const wchar_t* section, const std::wstring& key, const std::string& value) {
  std::wstring v(value.begin(), value.end());
  WritePrivateProfileStringW(section, key.c_str(), v.c_str(), File().c_str());
}

void ClearSection(const wchar_t* section) { WritePrivateProfileStringW(section, nullptr, nullptr, File().c_str()); }

Values& Get() { return g_values; }

}  // namespace Config
