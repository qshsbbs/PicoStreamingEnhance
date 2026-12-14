@echo off
setlocal
cd /d "%~dp0"
call env.bat
if errorlevel 1 exit /b 1
call build.bat
if errorlevel 1 exit /b 1
call config\build_config.bat
if errorlevel 1 exit /b 1
call setup\build_setup.bat
if errorlevel 1 exit /b 1
echo [OK] PicoStreamingEnhance 3.01: setup\build\PicoStreamingEnhance-3.01-Setup.exe
