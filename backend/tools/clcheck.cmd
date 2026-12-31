@echo off
setlocal
call "C:\Program Files\Microsoft Visual Studio\18\Community\Common7\Tools\VsDevCmd.bat" -arch=x64 -host_arch=x64 > nul 2>&1
if errorlevel 1 exit /b 1
if "%ARDVARK_OBJ%"=="" set ARDVARK_OBJ=%TEMP%\ardvark_check
if not exist "%ARDVARK_OBJ%" mkdir "%ARDVARK_OBJ%"
cl /nologo /std:c++20 /EHsc /utf-8 /MP /c /W3 /wd4244 /wd4267 /wd4305 /wd4996 /DNOMINMAX /DWIN32_LEAN_AND_MEAN /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS /I src\exps\external\src /I include /I src /I src\update /I deps\httplib /I third_party\imgui /I third_party\imgui\backends /Fo"%ARDVARK_OBJ%\\" %*
