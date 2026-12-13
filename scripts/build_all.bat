@echo off
setlocal enabledelayedexpansion
if "%QNX_HOST%"=="" (
    if not "%QNX_SDP_ROOT%"=="" (
        call "%QNX_SDP_ROOT%\qnxsdp-env.bat" >NUL
    ) else if exist "C:\qnx800\qnxsdp-env.bat" (
        call "C:\qnx800\qnxsdp-env.bat" >NUL
    ) else (
        echo [ERROR] Source qnxsdp-env.bat or set QNX_SDP_ROOT before running build_all.bat
        exit /b 1
    )
)
if errorlevel 1 exit /b 1

for %%I in ("%~dp0..") do set "ROOT=%%~fI"
set INC=%ROOT%\include
set SRC=%ROOT%\src
set OUT=%ROOT%\build
if not exist "%OUT%" mkdir "%OUT%"

for %%A in (x86_64 aarch64le) do (
    echo [BUILD] Target gcc_nto%%A ...
    qcc -Vgcc_nto%%A -std=gnu11 -O3 -Wall -Wextra -I"%INC%" "%SRC%\pmtp_stiefel_core.c" "%SRC%\pmtp_resmgr.c" -o "%OUT%\pmtp_resmgr_%%A" -lm || exit /b 1
    qcc -Vgcc_nto%%A -std=gnu11 -O3 -Wall -Wextra -I"%INC%" "%SRC%\pmtp_stiefel_core.c" "%SRC%\mth_rt_vm.c" -o "%OUT%\mth_rt_vm_%%A" -lm || exit /b 1
    qcc -Vgcc_nto%%A -std=gnu11 -O3 -Wall -Wextra -I"%INC%" "%SRC%\pmtp_stiefel_core.c" "%SRC%\pmtp_profiler_agent.c" -o "%OUT%\pmtp_profiler_agent_%%A" -lm || exit /b 1
)

echo [BUILD] ALL 6 QNX 8.0 BINARIES COMPILED SUCCESSFULLY.
dir /B "%OUT%"
exit /b 0
