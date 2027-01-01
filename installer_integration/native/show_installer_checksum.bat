@echo off
rem Prints the SHA-256 checksum of the built installer, for the
rem "installer_sha256" line in release_config.json (see the READ ME,
rem "HOW TO PUBLISH A NEWER INSTALLER"). The checksum is also copied.
setlocal
cd /d "%~dp0"
set "EXE=dist\CsgoProjectInstaller.exe"
if not exist "%EXE%" (
  echo The installer has not been built yet.
  echo Double-click build_native_installer.bat first.
  echo.
  pause
  exit /b 1
)
set "HASH="
for /f "skip=1 delims=" %%A in ('certutil -hashfile "%EXE%" SHA256 ^| findstr /v /c:"CertUtil"') do (
  if not defined HASH set "HASH=%%A"
)
set "HASH=%HASH: =%"
echo SHA-256 checksum of %EXE%:
echo.
echo   %HASH%
echo.
echo The line for release_config.json:
echo.
echo   "installer_sha256": "%HASH%"
echo.
<nul set /p "=%HASH%" | clip
echo The checksum is copied, ready to paste.
echo.
pause
