#include "core/Log.h"

#include <windows.h>

#include <cstdarg>
#include <cstdio>
#include <mutex>

#include "Brand.h"
#include "core/Paths.h"

namespace {

std::mutex g_lock;
FILE* g_file = nullptr;

void Write(const char* level, const char* fmt, va_list args) {
  char msg[2048];
  vsnprintf(msg, sizeof msg, fmt, args);

  SYSTEMTIME t;
  GetLocalTime(&t);
  std::lock_guard guard(g_lock);
  if (!g_file) return;
  fprintf(g_file, "%02d:%02d:%02d.%03d [%s] %s\n", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, level, msg);
  fflush(g_file);  // Flush every line so the log survives a crash.
}

}  // namespace

namespace Log {

void Open() {
  std::lock_guard guard(g_lock);
  if (g_file) return;
  std::wstring dir = Paths::DataDir();
  std::wstring cur = dir + L"\\" + Brand::LogFile;
  std::wstring prev = dir + L"\\" + Brand::PrevLogFile;
  MoveFileExW(cur.c_str(), prev.c_str(), MOVEFILE_REPLACE_EXISTING);
  g_file = _wfsopen(cur.c_str(), L"w", _SH_DENYWR);
}

#define TK_LOG_FN(name, level)  \
  void name(const char* fmt, ...) { \
    va_list args;                 \
    va_start(args, fmt);          \
    Write(level, fmt, args);      \
    va_end(args);                 \
  }
TK_LOG_FN(Info, "info")
TK_LOG_FN(Warn, "warn")
TK_LOG_FN(Error, "error")
#undef TK_LOG_FN

}  // namespace Log
