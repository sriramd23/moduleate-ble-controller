@echo off
REM ---------------------------------------------------------------------
REM build-t06-next.bat - batch15 copy of build-t06-d1.bat (which is unchanged).
REM Runs the existing T06 native suites plus the channel-select tests.
REM
REM Host-only.  Flashes nothing, touches no hardware, uses no TI tool.
REM A pass is a SOFTWARE result (evidence origin: native_test, synthetic).
REM
REM Toolchain discovery mirrors scripts/native-build.bat (MSVC via vswhere).
REM Outputs go to build\t06-next\native\ only (build\t06-d1 is not touched).
REM ---------------------------------------------------------------------
setlocal enabledelayedexpansion

for %%I in ("%~dp0..\..") do set "ROOT=%%~fI"
set "OUT=%ROOT%\build\t06-next\native"

set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" (
    echo ERROR: vswhere.exe not found at "%VSWHERE%".
    exit /b 2
)

set "VSPATH="
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSPATH=%%i"
if "%VSPATH%"=="" (
    echo ERROR: no Visual Studio installation with the MSVC x64 C/C++ tools.
    exit /b 2
)

call "%VSPATH%\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 (
    echo ERROR: vcvars64.bat failed.
    exit /b 2
)

if not exist "%OUT%" mkdir "%OUT%"

echo === toolchain ===
cl 2>&1 | findstr /C:"Version"

echo.
echo === existing T06 adapter/diagnostic suite (unchanged source) ===
cl /nologo /W4 /WX /std:c11 /Zi /Od ^
   /I "%ROOT%\driver\include" ^
   /I "%ROOT%\firmware\mspm0\include" ^
   /I "%ROOT%\tests\firmware" ^
   /Fe:"%OUT%\test_t06_adapter.exe" ^
   /Fo:"%OUT%\\" /Fd:"%OUT%\test_t06.pdb" ^
   "%ROOT%\tests\firmware\test_t06_adapter.c" ^
   "%ROOT%\tests\firmware\mock_i2c.c" ^
   "%ROOT%\firmware\mspm0\src\t06_i2c_adapter.c" ^
   "%ROOT%\firmware\mspm0\src\t06_diag.c" ^
   "%ROOT%\firmware\mspm0\src\t06_clock_mspm0.c" ^
   "%ROOT%\driver\core\ads1115.c"
if errorlevel 1 exit /b 1
"%OUT%\test_t06_adapter.exe"
if errorlevel 1 exit /b 1

echo.
echo === existing MSPM0 binding/timebase suite (synthetic register model) ===
cl /nologo /W4 /WX /std:c11 /Zi /Od ^
   /I "%ROOT%\firmware\mspm0\include" ^
   /Fe:"%OUT%\test_t06_mspm0_binding.exe" ^
   /Fo:"%OUT%\\" /Fd:"%OUT%\test_t06_binding.pdb" ^
   "%ROOT%\tests\firmware\test_t06_mspm0_binding.c" ^
   "%ROOT%\firmware\mspm0\src\t06_i2c_mspm0.c"
if errorlevel 1 exit /b 1
"%OUT%\test_t06_mspm0_binding.exe"
if errorlevel 1 exit /b 1

echo.
echo === channel-select admission + diagnostic MUX (synthetic mock) ===
cl /nologo /W4 /WX /std:c11 /Zi /Od ^
   /I "%ROOT%\driver\include" ^
   /I "%ROOT%\firmware\mspm0\include" ^
   /I "%ROOT%\tests\firmware" ^
   /Fe:"%OUT%\test_t06_chan_select.exe" ^
   /Fo:"%OUT%\\" /Fd:"%OUT%\test_t06_chan.pdb" ^
   "%ROOT%\tests\firmware\test_t06_chan_select.c" ^
   "%ROOT%\tests\firmware\mock_i2c.c" ^
   "%ROOT%\firmware\mspm0\target\t06_chan_select.c" ^
   "%ROOT%\firmware\mspm0\src\t06_i2c_adapter.c" ^
   "%ROOT%\firmware\mspm0\src\t06_diag.c" ^
   "%ROOT%\driver\core\ads1115.c"
if errorlevel 1 exit /b 1
"%OUT%\test_t06_chan_select.exe"
if errorlevel 1 exit /b 1

echo.
echo T06 next native tests passed. This is NOT hardware evidence.
exit /b 0
