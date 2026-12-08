@echo off
REM ---------------------------------------------------------------------
REM controller-motion-runtime-native-build.bat - configure, build and run the native
REM controller motion runtime tests (20 October dispatch).
REM
REM Runs on the host; flashes nothing, touches no hardware and installs
REM nothing.  A pass is a SOFTWARE result on synthetic fixtures (evidence
REM origin: native_test).  It is not physical calibration, HID or BLE evidence.
REM
REM Usage, from the repository root:
REM     scripts\controller-motion-runtime-native-build.bat
REM
REM Uses the same discovery route as scripts\native-build.bat: vswhere locates
REM Visual Studio, vcvars64.bat imports the MSVC x64 environment, then the
REM CMake, Ninja and CTest shipped with the Build Tools are used unless they
REM are already on PATH.  Output goes to build\controller-motion-runtime.
REM ---------------------------------------------------------------------
setlocal enabledelayedexpansion

set "ROOT=%~dp0.."
set "SOURCE_DIR=%ROOT%\tests\controller_motion_runtime"
set "BUILD_DIR=%ROOT%\build\controller-motion-runtime"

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
if not exist "%NINJA_EXE%" if "%NINJA_EXE%" neq "ninja" (
    echo ERROR: ninja not found on PATH or in the Build Tools.
    exit /b 2
)
if not exist "%CTEST_EXE%" if "%CTEST_EXE%" neq "ctest" (
    echo ERROR: ctest not found on PATH or in the Build Tools.
    exit /b 2
)

echo === toolchain ===
cl 2>&1 | findstr /C:"Version"
"%CMAKE_EXE%" --version
"%NINJA_EXE%" --version

echo.
echo === configure ===
"%CMAKE_EXE%" --fresh -S "%SOURCE_DIR%" -B "%BUILD_DIR%" -G Ninja ^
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
echo Controller native tests passed. Synthetic software result only; NOT
echo physical calibration, HID, BLE or hardware evidence.
exit /b 0






