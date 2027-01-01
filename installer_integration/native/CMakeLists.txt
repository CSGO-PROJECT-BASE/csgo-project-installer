# CS:GO Project Installer (native). Built by build_native_installer.bat.
cmake_minimum_required(VERSION 3.20)
project(CsgoProjectInstaller LANGUAGES CXX RC)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "Build the installer as 64-bit (-A x64), like the launcher.")
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# The C++ runtime is built into the exe, so the installer runs on a PC that
# does not have the Visual C++ Redistributable yet (it installs it).
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# The resource file names the icon, fonts and pictures by full path.
set(ROOT "${CMAKE_CURRENT_SOURCE_DIR}")
configure_file(src/resources.rc.in "${CMAKE_CURRENT_BINARY_DIR}/resources.rc" @ONLY)

add_executable(CsgoProjectInstaller WIN32
    src/main.cpp
    src/ui.cpp
    src/app.cpp
    src/app_csgo_from_steam.cpp
    src/app_other_way.cpp
    src/app_steam_removal.cpp
    src/app_valve_files.cpp
    src/csgo_from_steam.cpp
    src/steam_client.cpp
    src/steam_settings_copy.cpp
    src/engine.cpp
    src/engine_addresses.cpp
    src/engine_failures.cpp
    src/engine_help_info.cpp
    src/engine_leftovers.cpp
    src/engine_patch.cpp
    src/engine_problem_report.cpp
    src/engine_programs.cpp
    src/engine_registry.cpp
    src/engine_self_update.cpp
    src/engine_shortcuts.cpp
    src/engine_uninstall.cpp
    src/valve_files.cpp
    src/game_rewrites.cpp
    src/engine_windows_parts.cpp
    src/net.cpp
    src/json.cpp
    src/util.cpp
    src/inflate.cpp
    src/i18n.cpp
    src/file_check_cache.cpp
    "${CMAKE_CURRENT_BINARY_DIR}/resources.rc"
)
# The resource compiler does not notice when the words change: say so.
set_source_files_properties("${CMAKE_CURRENT_BINARY_DIR}/resources.rc" PROPERTIES
    OBJECT_DEPENDS "${ROOT}/i18n/installer_strings.json")
target_include_directories(CsgoProjectInstaller PRIVATE src)
target_compile_definitions(CsgoProjectInstaller PRIVATE UNICODE _UNICODE NOMINMAX _CRT_SECURE_NO_WARNINGS)
if(MSVC)
    target_compile_options(CsgoProjectInstaller PRIVATE /utf-8 /W3 /permissive- /EHsc $<$<CONFIG:Release>:/O2>)
    # The manifest (administrator, sharp text on high-DPI screens) is in the
    # resource file, so the linker must not add a second one.
    target_link_options(CsgoProjectInstaller PRIVATE /MANIFEST:NO)
    # The installer runs as administrator, often from Downloads. DLLs that are
    # not on Windows' protected list are loaded late, after main() has told
    # Windows to look only in System32, and the load flag below says the same
    # for everything else, so a DLL dropped next to the installer is never used.
    target_link_options(CsgoProjectInstaller PRIVATE
        /DELAYLOAD:winhttp.dll /DELAYLOAD:dwmapi.dll /DELAYLOAD:uxtheme.dll /DELAYLOAD:gdiplus.dll
        /DELAYLOAD:bcrypt.dll /DELAYLOAD:comctl32.dll /DELAYLOAD:version.dll /DEPENDENTLOADFLAG:0x800)
    target_link_libraries(CsgoProjectInstaller PRIVATE delayimp)
    # Paths inside the resource file are written as UTF-8.
    set(CMAKE_RC_FLAGS "${CMAKE_RC_FLAGS} /c65001")
endif()
# Checks, only with -DCS_TESTS=ON.
if(CS_TESTS)
    include(tests/tests.cmake)
endif()
target_link_libraries(CsgoProjectInstaller PRIVATE
    winhttp ws2_32 bcrypt shell32 ole32 uuid gdiplus shlwapi dwmapi uxtheme comctl32 advapi32 user32 gdi32 version)
