@echo off
setlocal
cd /d "%~dp0"
call ..\env.bat
if errorlevel 1 exit /b 1
if not exist build mkdir build
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0restore_webview2.ps1"
if errorlevel 1 exit /b 1
rc /nologo /fo build\config.res resource.rc
if errorlevel 1 exit /b 1
cl /nologo /O2 /MT /EHsc /std:c++20 /I"%SDK%\Include\%SDKV%\cppwinrt" /W3 /utf-8 /DUNICODE /D_UNICODE ^
   /Fe:build\PicoStreamingEnhance.exe /Fo:build\ ^
   PicoStreamingEnhance.cpp adaptive_asw.cpp build\config.res sdk\WebView2LoaderStatic.lib ^
   /link /SUBSYSTEM:WINDOWS user32.lib gdi32.lib comctl32.lib advapi32.lib shell32.lib ole32.lib version.lib shlwapi.lib
if errorlevel 1 exit /b 1
echo [OK] config\build\PicoStreamingEnhance.exe
