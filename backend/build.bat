@echo off
setlocal
call "C:\Program Files\Microsoft Visual Studio\18\Community\Common7\Tools\VsDevCmd.bat" -arch=x64 -host_arch=x64 > nul 2>&1
if errorlevel 1 exit /b 1
cmake -S "%~dp0." -B "%~dp0build" -G "Visual Studio 18 2026" -A x64
if errorlevel 1 exit /b 1
cmake --build "%~dp0build" --config Release --parallel
if errorlevel 1 exit /b 1
echo Backend built at %~dp0build\bin\ardvark-backend.exe
