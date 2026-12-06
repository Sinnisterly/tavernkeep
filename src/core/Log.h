#pragma once

// Plain text log next to the game. The last run is kept as Tavernkeep.prev.log.
namespace Log {
void Open();
void Info(const char* fmt, ...);
void Warn(const char* fmt, ...);
void Error(const char* fmt, ...);
}  // namespace Log
