@echo off
setlocal
cd /d "%~dp0"
call ..\env.bat
if errorlevel 1 exit /b 1
if not exist build mkdir build
rc /nologo /fo build\setup.res resource.rc
if errorlevel 1 exit /b 1
cl /nologo /O2 /MT /EHsc /std:c++17 /W3 /utf-8 /DUNICODE /D_UNICODE ^
   /Fe:build\PicoStreamingEnhance-3.01-Setup.exe /Fo:build\ ^
   Installer.cpp build\setup.res ^
   /link /SUBSYSTEM:WINDOWS user32.lib gdi32.lib comctl32.lib advapi32.lib shell32.lib ole32.lib
if errorlevel 1 exit /b 1
echo [OK] setup\build\PicoStreamingEnhance-3.01-Setup.exe
