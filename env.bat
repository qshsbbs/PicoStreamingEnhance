@echo off
rem Use an existing x64 developer environment, or discover the local VS installation.
if /i "%VSCMD_ARG_TGT_ARCH%"=="x64" if defined WindowsSdkDir if defined WindowsSDKVersion goto ready
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" goto missing
set "VSROOT="
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSROOT=%%i"
if not defined VSROOT goto missing
call "%VSROOT%\Common7\Tools\VsDevCmd.bat" -no_logo -host_arch=x64 -arch=x64
if errorlevel 1 exit /b 1
:ready
set "SDK=%WindowsSdkDir%"
set "SDKV=%WindowsSDKVersion%"
if not exist "%SDK%\Include\%SDKV%\cppwinrt\winrt\base.h" goto missing
exit /b 0
:missing
echo Install Visual Studio C++ x64 tools and the Windows SDK, or use an x64 developer command prompt.
exit /b 1
