@echo off
rem Builds hlslshot.exe with the Visual Studio C++ compiler (any edition, or the free Build Tools).
rem ".\build.cmd examples" also builds the program that generates the example meshes.
setlocal
cd /d "%~dp0"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" goto missing
for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%i"
if not defined VS goto missing
set "PATH=%PATH%;%ProgramFiles(x86)%\Microsoft Visual Studio\Installer"
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul || goto missing
if not exist build mkdir build
set "FLAGS=/nologo /O2 /EHsc /std:c++17 /utf-8 /W4 /MT /D_SILENCE_ALL_CXX17_DEPRECATION_WARNINGS"
cl %FLAGS% src\hlslshot.cpp /Fobuild\ /Fe:build\hlslshot.exe || exit /b 1
if /i "%~1"=="examples" cl %FLAGS% examples\generate\generate.cpp /Fobuild\ /Fe:build\generate.exe || exit /b 1
exit /b 0
:missing
echo The Visual Studio C++ compiler was not found. Install "Build Tools for Visual Studio"
echo with the "Desktop development with C++" workload, then run this file again.
exit /b 1
