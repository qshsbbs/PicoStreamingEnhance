@echo off
setlocal
cd /d "%~dp0.."
call env.bat
if errorlevel 1 exit /b 1
if not exist build mkdir build
cl /nologo /MT /std:c++17 /utf-8 /W3 /EHsc /DUNICODE /D_UNICODE /Fe:build\debug-check.exe /Fo:build\ tests\debug.cpp
if errorlevel 1 exit /b 1
build\debug-check.exe
