#pragma once

// Everything that names the menu lives here, so a renamed build only changes this file.
namespace Brand {
inline constexpr wchar_t Name[] = L"Tavernkeep";
inline constexpr wchar_t Credit[] = L"by loathecsgo";
inline constexpr bool ShowLogo = false;  // the "by Loathe" image. Off draws the Credit text instead
inline constexpr char Version[] = "0.1.2";
inline constexpr wchar_t LogFile[] = L"Tavernkeep.log";
inline constexpr wchar_t PrevLogFile[] = L"Tavernkeep.prev.log";
}  // namespace Brand
