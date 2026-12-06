#pragma once

namespace StartupReport {
// Game path, exe version, branch hints and the module list.
void Write();
// Lists modules loaded since the first list. Used to see what loads once the game is running.
void WriteLateModules();
}  // namespace StartupReport
