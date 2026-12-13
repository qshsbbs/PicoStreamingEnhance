@echo off
REM ============================================================================
REM  Build: proxy ps_common.dll (bitrate unlock + mic latency guard), x64 release
REM ============================================================================
setlocal
cd /d "%~dp0"
call env.bat
if errorlevel 1 exit /b 1
if not exist build mkdir build

rc /nologo /fo build\proxy.res src\resource.rc
if errorlevel 1 exit /b 1
echo [1/2] building ps_common.dll ...
cl /nologo /LD /O2 /MT /EHsc /W3 /utf-8 /std:c++17 /DNDEBUG /DUNICODE /D_UNICODE ^
   /Fe:build\ps_common.dll /Fo:build\ /Fd:build\ ^
   src\dllmain.cpp src\mic_guard.cpp build\proxy.res ^
   /link /DEF:src\ps_common.def ole32.lib /OUT:build\ps_common.dll
if errorlevel 1 (
  echo [ERROR] dll build failed
  exit /b 1
)

echo.
echo [2/2] export summary:
dumpbin /exports build\ps_common.dll | findstr /R /C:"number of functions" /C:"number of names"
echo.
echo [OK] build\ps_common.dll
