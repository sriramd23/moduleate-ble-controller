@echo off
REM ---------------------------------------------------------------------
REM native-build.bat - configure, build and run the native ADS1115 tests.
REM
REM Task T01 deliverable.  Runs on the host; flashes nothing and touches no
REM hardware.  A pass is a SOFTWARE result (evidence origin: native_test).
REM
REM Usage, from the repository root:
REM     scripts\native-build.bat
REM
REM It locates Visual Studio with vswhere, imports the MSVC x64 environment,
REM then uses the CMake and Ninja that ship with the Build Tools.  Exact
REM versions observed on this machine are recorded in docs/toolchain.md; this
REM script deliberately does not pin a path, so another machine with the same
REM component set can run it unchanged.
REM ---------------------------------------------------------------------
setlocal enabledelayedexpansion

set "ROOT=%~dp0.."
set "BUILD_DIR=%ROOT%\build\native"

set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" (
    echo ERROR: vswhere.exe not found at "%VSWHERE%".
    echo        Visual Studio / Build Tools does not appear to be installed.
    exit /b 2
)

set "VSPATH="
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSPATH=%%i"
if "%VSPATH%"=="" (
    echo ERROR: no Visual Studio installation with the MSVC x64 C/C++ tools.
    exit /b 2
)

set "VCVARS=%VSPATH%\VC\Auxiliary\Build\vcvars64.bat"
if not exist "%VCVARS%" (
    echo ERROR: vcvars64.bat not found at "%VCVARS%".
    exit /b 2
)

call "%VCVARS%" >nul
if errorlevel 1 (
    echo ERROR: vcvars64.bat failed.
    exit /b 2
)

REM CMake and Ninja ship with the Build Tools but are not on PATH by default.
set "CMAKE_EXE=cmake"
where cmake >nul 2>&1 || set "CMAKE_EXE=%VSPATH%\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
set "NINJA_EXE=ninja"
where ninja >nul 2>&1 || set "NINJA_EXE=%VSPATH%\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe"
set "CTEST_EXE=ctest"
where ctest >nul 2>&1 || set "CTEST_EXE=%VSPATH%\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\ctest.exe"

if not exist "%CMAKE_EXE%" if "%CMAKE_EXE%" neq "cmake" (
    echo ERROR: cmake not found on PATH or in the Build Tools.
    exit /b 2
)

echo === toolchain ===
cl 2>&1 | findstr /C:"Version"
"%CMAKE_EXE%" --version
"%NINJA_EXE%" --version

echo.
echo === configure ===
"%CMAKE_EXE%" -S "%ROOT%\driver\native" -B "%BUILD_DIR%" -G Ninja ^
    -DCMAKE_MAKE_PROGRAM="%NINJA_EXE%" -DCMAKE_BUILD_TYPE=Debug
if errorlevel 1 exit /b 1

echo.
echo === build ===
"%CMAKE_EXE%" --build "%BUILD_DIR%"
if errorlevel 1 exit /b 1

echo.
echo === test ===
"%CTEST_EXE%" --test-dir "%BUILD_DIR%" --output-on-failure
if errorlevel 1 exit /b 1

echo.
echo Native software tests passed. This is NOT hardware evidence.
exit /b 0
