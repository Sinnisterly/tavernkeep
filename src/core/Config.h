#pragma once
#include <string>

// Settings saved to Tavernkeep.ini in the data folder. Loaded once at startup, saved when changed.
namespace Config {

struct Values {
  int menuKey = 0x77;        // F8. F1 is the game's console, so it is never a default.
  float menuScale = 1.0f;    // on top of the scale that follows the game's resolution
  bool warningSeen = false;  // the one-time warning about changes being saved to your hero
  bool dumpClasses = false;  // writes TavernkeepDump\classes.txt at startup (for development)
  bool rememberRows = false; // keeps which rows are on, and their values, for the next start
  int allyKey = 0;           // turns the enemy you aim at, with the menu closed. 0 is no key
  int spawnKey = 0;          // repeats your last enemy or tower spawn where you aim. 0 is no key
};

void Load();
void Save();
Values& Get();

// Free-form text in the same file, for lists such as the remembered rows.
std::string ReadText(const wchar_t* section, const std::wstring& key);
void WriteText(const wchar_t* section, const std::wstring& key, const std::string& value);
void ClearSection(const wchar_t* section);

}  // namespace Config
