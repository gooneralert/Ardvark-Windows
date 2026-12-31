@echo off
setlocal

rem ============================================================
rem  install.bat - installs the latest Ardvark release (Windows)
rem  Downloads Ardvark.exe and the updater from the latest GitHub
rem  release with curl into:
rem    %USERPROFILE%\Downloads\Ardvark-Windows
rem  Then creates the Ardvark.lnk shortcut in that folder.
rem ============================================================

set "REPO=gooneralert/Ardvark-Windows"
set "RELEASE_URL=https://github.com/%REPO%/releases/latest/download"
set "INSTALL_DIR=%USERPROFILE%\Downloads\Ardvark-Windows"
set "TEMP_DIR=%TEMP%\ardvark_install"

echo [*] Installing Ardvark to %INSTALL_DIR%...

if not exist "%INSTALL_DIR%" goto :dir_ready

choice /C YN /M "A folder already exists at %INSTALL_DIR%. Overwrite it"
if errorlevel 2 goto :cancelled

echo [*] Removing existing folder...
rmdir /S /Q "%INSTALL_DIR%"
if exist "%INSTALL_DIR%" goto :remove_failed

:dir_ready
if exist "%TEMP_DIR%" rmdir /S /Q "%TEMP_DIR%"
mkdir "%TEMP_DIR%"

echo [*] Downloading latest Ardvark release (using curl)...
curl -L --fail --silent --show-error -o "%TEMP_DIR%\Ardvark.exe" "%RELEASE_URL%/Ardvark.exe"
if errorlevel 1 goto :download_failed
echo [+] Downloaded Ardvark.exe

curl -L --fail --silent --show-error -o "%TEMP_DIR%\updater.bat" "%RELEASE_URL%/updater.bat"
if errorlevel 1 goto :download_failed
curl -L --fail --silent --show-error -o "%TEMP_DIR%\updater.ps1" "%RELEASE_URL%/updater.ps1"
if errorlevel 1 goto :download_failed
echo [+] Downloaded updater.

echo [*] Installing files...
if not exist "%INSTALL_DIR%" mkdir "%INSTALL_DIR%"
copy /Y "%TEMP_DIR%\Ardvark.exe" "%INSTALL_DIR%\Ardvark.exe" >nul
if errorlevel 1 goto :install_failed
copy /Y "%TEMP_DIR%\updater.bat" "%INSTALL_DIR%\updater.bat" >nul
if errorlevel 1 goto :install_failed
copy /Y "%TEMP_DIR%\updater.ps1" "%INSTALL_DIR%\updater.ps1" >nul
if errorlevel 1 goto :install_failed

echo [*] Creating shortcut...
powershell -NoProfile -Command "$w = New-Object -ComObject WScript.Shell; $s = $w.CreateShortcut('%INSTALL_DIR%\Ardvark.lnk'); $s.TargetPath = '%INSTALL_DIR%\Ardvark.exe'; $s.WorkingDirectory = '%INSTALL_DIR%'; $s.Save()"
if errorlevel 1 echo [!] Could not create Ardvark.lnk. You can start %INSTALL_DIR%\Ardvark.exe directly.

rmdir /S /Q "%TEMP_DIR%" 2>nul

echo.
echo [+] Ardvark installed to %INSTALL_DIR%
echo     - Start Ardvark from %INSTALL_DIR%\Ardvark.lnk or Ardvark.exe
echo     - Run updater.bat in the same folder to get the latest release
echo.
pause
endlocal
exit /b 0

:cancelled
echo [!] Installation cancelled.
pause
endlocal
exit /b 1

:remove_failed
echo [!] Could not remove %INSTALL_DIR%. Close any open files in it and try again.
pause
endlocal
exit /b 1

:download_failed
echo.
echo [!] Failed to download the latest Ardvark release.
echo     Check your internet connection and that a release exists at:
echo     https://github.com/%REPO%/releases/latest
rmdir /S /Q "%TEMP_DIR%" 2>nul
pause
endlocal
exit /b 1

:install_failed
echo.
echo [!] Failed to install files to %INSTALL_DIR%.
rmdir /S /Q "%TEMP_DIR%" 2>nul
pause
endlocal
exit /b 1
