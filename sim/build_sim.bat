@echo off
rem Builds the board simulator with Visual Studio (CMake that ships with VS).
setlocal
set VSWHERE="%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq delims=" %%i in (`%VSWHERE% -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set VSDIR=%%i
if not defined VSDIR (
  echo Nie znaleziono Visual Studio z narzedziami C++ ^("Desktop development with C++"^).
  pause & exit /b 1
)
call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul || (pause & exit /b 1)
where cmake >nul 2>nul || (
  echo Brak CMake: w Visual Studio Installer dodaj "C++ CMake tools for Windows".
  pause & exit /b 1
)

cd /d "%~dp0"
cmake -S . -B ..\build\sim -A x64 || (pause & exit /b 1)
cmake --build ..\build\sim --config Release || (pause & exit /b 1)
pushd ..\build\sim
ctest -C Release --output-on-failure
popd
echo.
echo Gotowe: ..\build\sim\Release\seqsim.exe
start "" "..\build\sim\Release\seqsim.exe"
