@echo off
rem ===========================================================================
rem  CS:GO Project Installer (native, version 2) - build.
rem
rem  Makes dist\CsgoProjectInstaller.exe from the code in this folder.
rem  Needs Visual Studio 2022 with "Desktop development with C++", the same as
rem  the launcher. The easy way to run it is "BUILD INSTALLER.bat" in the
rem  "installer with manifest" folder, which also copies the result somewhere
rem  easy to find and prints its checksum.
rem ===========================================================================
setlocal EnableExtensions
title CS:GO Project Installer - native build
cd /d "%~dp0"

echo.
echo ================================================
echo     CS:GO PROJECT INSTALLER (NATIVE) BUILDER
echo ================================================
echo.

rem Everything the installer carries inside itself must be here first.
for %%F in (
    "assets\cs.ico"
    "assets\backdrop.png"
    "assets\mark_96.png"
    "assets\fonts\FrauncesSoft-Regular.ttf"
    "assets\fonts\FrauncesSoft-Medium.ttf"
    "assets\fonts\FrauncesSoft-Bold.ttf"
    "assets\fonts\FrauncesSoft-Black.ttf"
    "i18n\installer_strings.json"
) do (
    if not exist "%%~F" (
        set "CS_MISSING=%%~F"
        goto part_missing
    )
)

rem --- cmake -----------------------------------------------------------------
rem Same search as the launcher's build.bat: cmake on PATH first, otherwise the
rem one inside Visual Studio 2022. No brackets here, because the path to
rem vswhere contains "(x86)" and its ")" would end a bracketed block early.
echo [1/3] Finding Visual Studio 2022 and CMake...
set "CMAKE=cmake"
where cmake >nul 2>&1
if not errorlevel 1 goto have_cmake
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" set "VSWHERE=%ProgramFiles%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" goto no_vs
set "VSPATH="
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSPATH=%%i"
if not defined VSPATH goto no_vs
set "CMAKE=%VSPATH%\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
if not exist "%CMAKE%" goto no_cmake
:have_cmake
echo       using %CMAKE%

rem --- a build folder made somewhere else is thrown away ---------------------
rem CMake remembers the full path it was made at. If this folder was moved or
rem copied from another PC, start again instead of stopping with a message
rem about caches.
if not exist "build\CMakeCache.txt" goto cache_ok
set "CS_HERE=%CD:\=/%"
set "CS_CACHED="
for /f "usebackq tokens=1,* delims==" %%C in (`findstr /b /c:"CMAKE_HOME_DIRECTORY:INTERNAL=" "build\CMakeCache.txt"`) do set "CS_CACHED=%%D"
if /i "%CS_CACHED%"=="%CS_HERE%" goto cache_ok
echo       the old build folder was made somewhere else, starting again
rmdir /s /q "build"
:cache_ok

echo.
echo [2/3] Building...
rem CS_LIST_SHA256: set by BUILD INSTALLER FOR THIS RELEASE.bat, otherwise empty.
rem Always given, or CMake would go on with the number of the build before.
"%CMAKE%" -S . -B build -G "Visual Studio 17 2022" -A x64 "-DCS_LIST_SHA256=%CS_LIST_SHA256%"
if errorlevel 1 goto failed
"%CMAKE%" --build build --config Release
if errorlevel 1 goto failed
if not exist "build\Release\CsgoProjectInstaller.exe" goto failed

echo.
echo [3/3] Copying the finished installer...
if not exist dist mkdir dist
copy /y "build\Release\CsgoProjectInstaller.exe" "dist\CsgoProjectInstaller.exe" >nul
if errorlevel 1 goto copy_failed

echo.
echo Done: %CD%\dist\CsgoProjectInstaller.exe
echo It is one file with everything inside it. Give players that file.
echo.
call :maybe_pause
exit /b 0

rem Not inside the brackets above: a ")" in the folder name, such as "(frozen)",
rem would end them early and stop the build (29 Dec 2026).
:part_missing
echo ERROR: %CS_MISSING% is missing from:
echo %CD%
goto failed

:no_vs
echo ERROR: Visual Studio 2022 with "Desktop development with C++" was not found.
echo        Install it, or add that workload in the Visual Studio Installer.
goto failed

:no_cmake
echo ERROR: CMake was not found. Add "C++ CMake tools for Windows" in the
echo        Visual Studio Installer.
goto failed

:copy_failed
echo ERROR: could not copy the installer into dist. If dist\CsgoProjectInstaller.exe
echo        is open or running, close it and try again.
goto failed

:failed
echo.
echo ERROR: the build did not finish. The messages above say why.
echo.
call :maybe_pause
exit /b 1

rem Pause only when double-clicked, so the window stays open to be read, but
rem never when "BUILD INSTALLER.bat" runs this (it sets CS_NO_PAUSE).
:maybe_pause
if defined CS_NO_PAUSE goto :eof
echo %cmdcmdline% | find ".bat""" >nul
if not errorlevel 1 pause
goto :eof
