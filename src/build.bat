@echo off
rem Build LP1 Colonies Co-op mod (x86) -> dinput8.dll
rem Requires Visual Studio 2022 Build Tools (x86 cl.exe) and vcvars32.bat.
rem Paths are relative to this script; run it from the repository root or src\.

setlocal
cd /d "%~dp0"

if defined VCINSTALLDIR goto :build
set "VCVARS="
for /f "usebackq delims=" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath 2^>nul`) do set "VCVARS=%%i\VC\Auxiliary\Build\vcvars32.bat"
if not defined VCVARS set "VCVARS=%ProgramFiles(x86)%\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars32.bat"
if not exist "%VCVARS%" (
  echo vcvars32.bat not found. Run this from a "Developer Command Prompt for VS 2022" or install VS Build Tools.
  exit /b 1
)
call "%VCVARS%" >nul
if errorlevel 1 exit /b 1

:build
set "MH=%~dp0..\third_party\minhook"
cl /nologo /LD /O2 /EHsc /I "%MH%\include" /I "%MH%\src" lp1coop.cpp "%MH%\src\hook.c" "%MH%\src\buffer.c" "%MH%\src\trampoline.c" "%MH%\src\hde\hde32.c" "%MH%\src\hde\hde64.c" /Fe:dinput8.dll /link /DEF:lp1coop.def user32.lib gdi32.lib ws2_32.lib
if errorlevel 1 exit /b 1
echo Built %~dp0dinput8.dll
endlocal
