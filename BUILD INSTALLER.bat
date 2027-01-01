@echo off
rem ===========================================================================
rem  CS:GO Project - build the installer (version 2, the native one).
rem
rem  Double-click this. It:
rem    1. builds the installer from installer_integration\native
rem       (needs Visual Studio 2022 with "Desktop development with C++"),
rem    2. puts the finished file in the "INSTALLER HERE" folder next to this
rem       file, as CsgoProjectInstaller.exe - the one file players need,
rem    3. prints its SHA-256 checksum for the "installer_sha256" line in
rem       release_config.json, and copies the checksum ready to paste.
rem
rem  The old Python installer (installer.py) is not built by this any more.
rem ===========================================================================
setlocal EnableExtensions
title CS:GO Project - build the installer
cd /d "%~dp0"

set "NATIVE=installer_integration\native"
set "OUT=INSTALLER HERE"

if exist "%NATIVE%\build_native_installer.bat" goto have_native
echo.
echo  [X] %CD%\%NATIVE%\build_native_installer.bat is missing.
goto fail
:have_native

set "CS_NO_PAUSE_SAVED=%CS_NO_PAUSE%"
set "CS_NO_PAUSE=1"
call "%NATIVE%\build_native_installer.bat"
set "RESULT=%ERRORLEVEL%"
set "CS_NO_PAUSE=%CS_NO_PAUSE_SAVED%"
if not "%RESULT%"=="0" goto fail
if not exist "%NATIVE%\dist\CsgoProjectInstaller.exe" goto fail

if not exist "%OUT%" mkdir "%OUT%"
copy /y "%NATIVE%\dist\CsgoProjectInstaller.exe" "%OUT%\CsgoProjectInstaller.exe" >nul
if errorlevel 1 goto copy_failed

rem --- the checksum ----------------------------------------------------------
set "HASH="
for /f "skip=1 delims=" %%A in ('certutil -hashfile "%OUT%\CsgoProjectInstaller.exe" SHA256 ^| findstr /v /c:"CertUtil"') do (
  if not defined HASH set "HASH=%%A"
)
if defined HASH set "HASH=%HASH: =%"

echo.
echo  =============================================================
echo   Installer built.
echo.
echo     %CD%\%OUT%\CsgoProjectInstaller.exe
echo.
if not defined HASH goto no_hash
echo   SHA-256 checksum:
echo     %HASH%
echo.
echo   The line for release_config.json:
echo     "installer_sha256": "%HASH%"
<nul set /p "=%HASH%" | clip
echo.
echo   The checksum is copied, ready to paste.
:no_hash
echo  =============================================================
echo.
call :maybe_pause
exit /b 0

:copy_failed
echo.
echo  [X] Could not copy the installer into "%OUT%". If it is open or
echo      running from there, close it and try again.
goto fail

:fail
echo.
echo  INSTALLER NOT BUILT. The messages above say why.
echo.
call :maybe_pause
exit /b 1

:maybe_pause
if defined CS_NO_PAUSE goto :eof
echo %cmdcmdline% | find ".bat""" >nul
if not errorlevel 1 pause
goto :eof
