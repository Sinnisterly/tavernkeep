#pragma once
#include <string>

namespace Paths {
// Folder that holds DunDefGame.exe.
const std::wstring& GameDir();
// Where our files go: the game folder if we can write there, otherwise %LOCALAPPDATA%\Tavernkeep.
const std::wstring& DataDir();
}  // namespace Paths
