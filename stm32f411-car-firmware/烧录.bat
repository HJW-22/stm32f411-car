@echo off
chcp 65001 >nul
cd /d "%~dp0"

echo ============================================================
echo   Build + Flash  (CMSIS-DAP)   stm32f411-car-firmware
echo ============================================================
echo.

powershell -ExecutionPolicy Bypass -File "%~dp0flash-dap.ps1"
set RC=%ERRORLEVEL%

echo.
if "%RC%"=="0" (
  echo [OK] flashed.
) else (
  echo [FAIL] exit code %RC%
  echo.
  echo  1^) check the DAP is plugged in
  echo  2^) run build.ps1 first if the .elf is missing
)
echo.
pause
