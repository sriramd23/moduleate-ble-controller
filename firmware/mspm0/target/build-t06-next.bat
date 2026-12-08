@echo off
REM build-t06-next.bat - compile/link the T06 next-session selectable-channel
REM candidate (batch15). Copied from build-target.bat, which is unchanged.
REM Compile only: no flash, debug server or device access. Not hardware evidence.
REM The resulting image fully links the diagnostic, but reset does not power/mux
REM I2C. The runtime debugger gate and trigger both default to zero. Link against
REM the pinned SDK device command file directly; do not copy sample output.
setlocal
for %%I in ("%~dp0..\..\..") do set "ROOT=%%~fI"
set "SDK=D:/ti/mspm0_sdk_2_11_00_07/source"
set "CGT=D:/ti/ccs2101/ccs/tools/compiler/ti-cgt-armllvm_5.1.1.LTS"
set "OUT=%ROOT%\build\t06-next\target"
if not exist "%OUT%" mkdir "%OUT%"

"%CGT%/bin/tiarmclang.exe" --version
"%CGT%/bin/tiarmclang.exe" -D__MSPM0G3507__ -march=thumbv6m -mcpu=cortex-m0plus ^
  -mfloat-abi=soft -mlittle-endian -mthumb -O0 -g -Wall -Wextra -Werror -std=c11 ^
  -I"%SDK%" -I"%SDK%/third_party/CMSIS/Core/Include" ^
  -I"%ROOT%/driver/include" -I"%ROOT%/firmware/mspm0/include" -I"%ROOT%/firmware/mspm0/target" ^
  "%ROOT%/firmware/mspm0/target/t06_next_target_main.c" ^
  "%ROOT%/firmware/mspm0/target/t06_chan_select.c" ^
  "%ROOT%/firmware/mspm0/target/t06_clock_timg12.c" ^
  "%ROOT%/firmware/mspm0/target/t06_i2c1_dl.c" ^
  "%ROOT%/firmware/mspm0/src/t06_i2c_mspm0.c" ^
  "%ROOT%/firmware/mspm0/src/t06_i2c_adapter.c" ^
  "%ROOT%/firmware/mspm0/src/t06_diag.c" ^
  "%ROOT%/driver/core/ads1115.c" ^
  "%SDK%/ti/devices/msp/m0p/startup_system_files/ticlang/startup_mspm0g350x_ticlang.c" ^
  -Wl,-m"%OUT%/t06_next_channel_select_candidate.map" -Wl,-i"%SDK%" -Wl,-i"%CGT%/lib" ^
  -Wl,--diag_wrap=off -Wl,--display_error_number -Wl,--warn_sections -Wl,--rom_model ^
  "%SDK%/ti/devices/msp/m0p/linker_files/ticlang/mspm0g3507.cmd" ^
  -Wl,-l"ti/driverlib/lib/ticlang/m0p/mspm0g1x0x_g3x0x/driverlib.a" -Wl,-llibc.a ^
  -o "%OUT%/t06_next_channel_select_candidate.out"
if errorlevel 1 exit /b 1
echo T06 next-session channel-select candidate linked. Compile/link is NOT hardware evidence.
exit /b 0
