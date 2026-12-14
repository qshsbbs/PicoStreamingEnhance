@echo off
setlocal
cd /d "%~dp0.."
call env.bat
if errorlevel 1 exit /b 1
if not exist "setup\build\PicoStreamingEnhance-3.01-Setup.exe" exit /b 1
rc /nologo /fo setup\build\verification.res tests\verification.rc
if errorlevel 1 exit /b 1
cl /nologo /MT /std:c++17 /utf-8 /W3 /EHsc /DUNICODE /D_UNICODE /Fe:build\package-check.exe /Fo:build\ tests\package.cpp setup\build\verification.res /link advapi32.lib shell32.lib
if errorlevel 1 exit /b 1
build\package-check.exe setup\build\PicoStreamingEnhance-3.01-Setup.exe config\build\PicoStreamingEnhance.exe
if errorlevel 1 exit /b 1
cl /nologo /MT /std:c++17 /utf-8 /W3 /EHsc /DUNICODE /D_UNICODE /Fe:build\instance-check.exe /Fo:build\ tests\instances.cpp /link user32.lib
if errorlevel 1 exit /b 1
build\instance-check.exe
if errorlevel 1 exit /b 1
