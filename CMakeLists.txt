cmake_minimum_required(VERSION 3.25)
project(Tavernkeep LANGUAGES C CXX)

# The game is 32-bit, so the DLL has to be too.
if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
  message(FATAL_ERROR "Build with -A Win32. Dungeon Defenders is a 32-bit game.")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

add_library(Tavernkeep SHARED
  src/loader/DllMain.cpp
  src/loader/Dinput8Proxy.cpp
  src/loader/exports.def
  src/core/Log.cpp
  src/core/Paths.cpp
  src/core/StartupReport.cpp
  src/core/Config.cpp
  src/ue3/Mem.cpp
  src/ue3/Core.cpp
  src/ue3/Layout.cpp
  src/ue3/Dumper.cpp
  src/ue3/Game.cpp
  src/ue3/Call.cpp
  src/ue3/GameThread.cpp
  src/ue3/ScriptHook.cpp
  src/ue3/World.cpp
  src/features/Feature.cpp
  src/features/Scene.cpp
  src/features/Util.cpp
  src/features/Panels.cpp
  src/features/HeroTab.cpp
  src/features/DefenseTab.cpp
  src/features/CombatTab.cpp
  src/features/WaveTab.cpp
  src/features/LootTab.cpp
  src/features/EspTab.cpp
  src/features/SpawnTab.cpp
  src/features/WorldTab.cpp
  src/features/SavesTab.cpp
  src/render/Hooks.cpp
  src/render/Overlay.cpp
  src/render/Skin.cpp
  src/render/Menu.cpp
  src/render/Icons.cpp
  src/render/art/art.rc
)
target_include_directories(Tavernkeep PRIVATE src)

# Third party code, built with its own warning level so ours stays at /W4.
set(TP ${CMAKE_SOURCE_DIR}/third_party)
add_library(tk_thirdparty STATIC
  ${TP}/minhook/src/buffer.c
  ${TP}/minhook/src/hook.c
  ${TP}/minhook/src/trampoline.c
  ${TP}/minhook/src/hde/hde32.c
  ${TP}/imgui/imgui.cpp
  ${TP}/imgui/imgui_draw.cpp
  ${TP}/imgui/imgui_tables.cpp
  ${TP}/imgui/imgui_widgets.cpp
  ${TP}/imgui/backends/imgui_impl_dx9.cpp
  ${TP}/imgui/backends/imgui_impl_win32.cpp
)
target_include_directories(tk_thirdparty PUBLIC ${TP}/minhook/include ${TP}/imgui ${TP}/nanosvg/src)
target_compile_definitions(tk_thirdparty PUBLIC IMGUI_DEFINE_MATH_OPERATORS)
target_compile_definitions(tk_thirdparty PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS)
target_compile_options(tk_thirdparty PRIVATE /W1 /utf-8)
target_link_libraries(Tavernkeep PRIVATE tk_thirdparty)
target_compile_definitions(Tavernkeep PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE _CRT_SECURE_NO_WARNINGS)
target_compile_options(Tavernkeep PRIVATE /W4 /utf-8)
target_link_libraries(Tavernkeep PRIVATE psapi version d3d9)

# Ship as dinput8.dll, with a PDB for every build.
set_target_properties(Tavernkeep PROPERTIES OUTPUT_NAME "dinput8")
target_link_options(Tavernkeep PRIVATE /DEBUG /OPT:REF /OPT:ICF /INCREMENTAL:NO)
