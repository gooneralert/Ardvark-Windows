@echo off
rem ============================================================
rem  release.bat - build Ardvark and publish it as a GitHub release
rem
rem  Usage: release.bat [version]
rem    version : release version without the "v" (example: 1.2.0)
rem              Default: v1.0.<number of commits>
rem
rem  What it does:
rem    1. Stops a running Ardvark so the build can replace the exe.
rem    2. Builds the release exe (frontend, backend, Tauri app):
rem         frontend: npm run tauri build
rem    3. Stages the exe as Ardvark.exe.
rem    4. Creates a GitHub release with the GitHub CLI (gh) and uploads:
rem         Ardvark.exe, updater.bat, updater.ps1
rem
rem  Users install with install.bat and update with updater.bat.
rem  Needs: Node.js, Visual Studio with the C++ workload, GitHub CLI
rem  logged in. This file is not part of the consumer install.
rem ============================================================
setlocal
cd /d "%~dp0"

set "REPO=gooneralert/Ardvark-Windows"
set "ROOT=%~dp0"
set "RELEASE_EXE=%ROOT%frontend\src-tauri\target\release\ardvark.exe"
set "STAGE=%TEMP%\ardvark_release"

rem ---- Version tag ----
set "TAG=%~1"
if defined TAG set "EXPLICIT_TAG=1"
if defined TAG goto :have_tag

set "COMMITS="
for /f "usebackq delims=" %%i in (`git rev-list --count HEAD 2^>nul`) do set "COMMITS=%%i"
if defined COMMITS set "TAG=v1.0.%COMMITS%"
if defined TAG goto :have_tag

for /f "usebackq delims=" %%i in (`powershell -NoProfile -Command "Get-Date -Format yyyy.MM.dd-HHmm"`) do set "TAG=v%%i"

:have_tag
if /i not "%TAG:~0,1%"=="v" set "TAG=v%TAG%"

rem ---- Check the GitHub CLI ----
where gh >nul 2>nul
if errorlevel 1 goto :no_gh
gh auth status >nul 2>nul
if errorlevel 1 goto :no_auth

rem ---- Pick a free version tag when none was passed ----
if not defined EXPLICIT_TAG call :next_free_tag
echo [*] Release tag: %TAG%

rem ---- Stop a running Ardvark (it locks the exe the build writes) ----
echo [*] Stopping a running Ardvark...
taskkill /F /IM ardvark.exe >nul 2>nul
rem The backend copy unpacked by the app is named ardvark-backend-<hash>.exe.
rem taskkill does not take wildcards, so PowerShell stops those.
powershell -NoProfile -Command "Get-Process -Name 'ardvark-backend-*' -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue" >nul 2>nul
ping -n 2 127.0.0.1 >nul

rem ---- Build the release exe ----
echo [*] Building Ardvark (npm run tauri build)...
pushd "%ROOT%frontend"
call npm run tauri build
set "BUILD_EXIT=%ERRORLEVEL%"
popd
if not "%BUILD_EXIT%"=="0" goto :build_failed
if not exist "%RELEASE_EXE%" goto :build_failed
echo [+] Build complete.

rem ---- Stage the release files ----
echo [*] Staging release files...
if exist "%STAGE%" rmdir /S /Q "%STAGE%"
mkdir "%STAGE%"
copy /Y "%RELEASE_EXE%" "%STAGE%\Ardvark.exe" >nul
if errorlevel 1 goto :stage_failed

rem ---- Create the GitHub release ----
echo [*] Creating GitHub release %TAG% on %REPO%...
gh release create "%TAG%" "%STAGE%\Ardvark.exe" "%ROOT%updater.bat" "%ROOT%updater.ps1" -R "%REPO%" --title "Ardvark %TAG%" --notes "Ardvark %TAG% for Windows x64. Run install.bat to install, or run updater.bat to update." --latest > "%STAGE%\gh_out.txt" 2>&1
set "GH_EXIT=%ERRORLEVEL%"
type "%STAGE%\gh_out.txt"
if not "%GH_EXIT%"=="0" goto :release_failed

rmdir /S /Q "%STAGE%" 2>nul
echo.
echo [+] Release %TAG% is live:
echo     https://github.com/%REPO%/releases/tag/%TAG%
echo.
echo     Start ardvark.exe again to use the new build.
echo.
pause
endlocal
exit /b 0

:no_gh
echo [!] GitHub CLI (gh) was not found. Install it from https://cli.github.com/ and run "gh auth login".
goto :fail

:no_auth
echo [!] GitHub CLI is not logged in. Run: gh auth login
goto :fail

:build_failed
echo [!] Build failed.
goto :fail

:stage_failed
echo [!] Could not stage the release files.
if exist "%STAGE%" rmdir /S /Q "%STAGE%" 2>nul
goto :fail

:release_failed
if exist "%STAGE%\gh_out.txt" findstr /i /c:"virus" /c:"potentially unwanted" /c:"Operation did not complete" "%STAGE%\gh_out.txt" >nul 2>nul
if not errorlevel 1 (
    echo [!] Windows Defender blocked the exe. Add an exclusion in an admin PowerShell, then run again:
    echo     Add-MpPreference -ExclusionPath "%ROOT%"
    echo     Add-MpPreference -ExclusionPath "%STAGE%"
)
echo [!] Could not create the GitHub release.
echo     If release %TAG% already exists, pass a new version: release.bat 1.0.2
if exist "%STAGE%" rmdir /S /Q "%STAGE%" 2>nul
goto :fail

:fail
echo.
pause
endlocal
exit /b 1

:next_free_tag
set /a "TRIES=0"
:next_free_tag_loop
gh release view "%TAG%" -R "%REPO%" >nul 2>nul
if errorlevel 1 exit /b 0
set "P1="
set "P2="
set "P3="
for /f "tokens=1,2,3 delims=." %%a in ("%TAG%") do (
    set "P1=%%a"
    set "P2=%%b"
    set /a "P3=%%c+1" >nul 2>nul
)
if not defined P3 exit /b 0
set "TAG=%P1%.%P2%.%P3%"
set /a "TRIES+=1"
if %TRIES% GEQ 200 exit /b 0
goto :next_free_tag_loop
