# =============================================================================
#  用 CMSIS-DAP（含自制无线 DAP）烧录 STM32F411 小车固件
#
#  为什么单独有这个脚本：
#    build.ps1 的 -Flash 里写死了 interface/stlink.cfg（ST-Link 专用），
#    而本机用的是自制高速无线 CMSIS-DAP 仿真器 → 换成 interface/cmsis-dap.cfg。
#    build.ps1 本身一个字都不用改（它是 UTF-8 BOM，别乱动）。
#
#  用法:
#    powershell -ExecutionPolicy Bypass -File flash-dap.ps1
#    powershell -ExecutionPolicy Bypass -File flash-dap.ps1 -File build\Debug\stm32f411-car-firmware.hex
#    powershell -ExecutionPolicy Bypass -File flash-dap.ps1 -OnlyConnect     # 只测连接不烧
#
#  ⚠️ 本文件必须存成 UTF-8 with BOM（PS 5.1 按 ANSI 读无 BOM 的中文会乱码）
# =============================================================================
param(
    [string]$File = "",
    [string]$Target = "Debug",
    [switch]$OnlyConnect,
    [int]$Speed = 0,              # kHz，0 = 用配置默认值
    [string]$Interface = "cmsis-dap"
)

$ErrorActionPreference = "Continue"
$root = Split-Path -Parent $MyInvocation.MyCommand.Path
Set-Location $root

$OCDDIR = Join-Path $env:USERPROFILE ".embedded\tools\xpack-openocd-0.12.0-7"
$OCD    = Join-Path $OCDDIR "bin\openocd.exe"

# 本机这套 openocd 的脚本目录在 share\openocd\scripts（不是 openocd\scripts）
$cands = @(
    (Join-Path $OCDDIR "share\openocd\scripts"),
    (Join-Path $OCDDIR "openocd\scripts"),
    (Join-Path $OCDDIR "scripts")
)
$OCDSCR = $cands | Where-Object { Test-Path (Join-Path $_ "interface") } | Select-Object -First 1

if (-not (Test-Path $OCD)) { Write-Host "找不到 openocd: $OCD" -ForegroundColor Red; exit 1 }
if (-not $OCDSCR)          { Write-Host "找不到 openocd 脚本目录，检查 $OCDDIR" -ForegroundColor Red; exit 1 }

if ($File -eq "") { $File = Join-Path $root "build\$Target\stm32f411-car-firmware.elf" }

Write-Host ""
Write-Host "=== 烧录 (CMSIS-DAP) ===" -ForegroundColor Cyan
Write-Host "openocd  : $OCD"
Write-Host "脚本目录 : $OCDSCR"
Write-Host "接口     : interface/$Interface.cfg"
Write-Host "固件     : $File"
Write-Host ""

# 🔴 关键：自制 Horco CMSIS-DAP v2 用的是自定义 VID/PID（0xFAED:0x4873），
#    openocd 不会自动匹配它，会报 "unable to find a matching CMSIS-DAP device"。
#    必须在 init 之前用 cmsis_dap_vid_pid 显式绑定。
$common = @("-s", $OCDSCR, "-f", "interface/$Interface.cfg", "-c", "cmsis_dap_vid_pid 0xFAED 0x4873", "-f", "target/stm32f4x.cfg")
if ($Speed -gt 0) { $common += @("-c", "adapter speed $Speed") }

# ---------------------------------------------------------------- 1) 连接测试
Write-Host "--- 1/2 连接测试（应打印出 cortex_m / flash 信息）" -ForegroundColor Cyan
& $OCD @common -c "init; targets; flash probe 0; exit"
if ($LASTEXITCODE -ne 0) {
    Write-Host ""
    Write-Host "连接失败。按顺序查：" -ForegroundColor Red
    Write-Host "  1. 无线 DAP 是否已连上（它的服务端/配对是否已建立）"
    Write-Host "  2. 目标板是否已上电（DAP 不供电）"
    Write-Host "  3. SWD 四根线：SWDIO(PA13) / SWCLK(PA14) / GND / (可选 3.3V 参考)"
    Write-Host "  4. 降速：加 -Speed 500 再试"
    Write-Host "  5. 换接口：如果它其实是 ST-Link 协议，用 -Interface stlink"
    exit 1
}
if ($OnlyConnect) { Write-Host "连接正常（-OnlyConnect，未烧录）" -ForegroundColor Green; exit 0 }

# ---------------------------------------------------------------- 2) 烧录
if (-not (Test-Path $File)) {
    Write-Host "找不到固件: $File" -ForegroundColor Red
    Write-Host "先跑 build.ps1 构建，或用 -File 指定 .hex/.bin/.elf" -ForegroundColor Yellow
    exit 1
}
Write-Host ""
Write-Host "--- 2/2 烧录 + 校验 + 复位" -ForegroundColor Cyan
$FileFwd = $File -replace '\\', '/'   # openocd 的 Tcl 会把 \ 当转义符吃掉，必须用正斜杠
& $OCD @common -c "program `"$FileFwd`" verify reset exit"
if ($LASTEXITCODE -ne 0) { Write-Host "烧录失败" -ForegroundColor Red; exit 1 }
Write-Host "烧录完成 ✅（PC13 心跳灯应该开始闪）" -ForegroundColor Green
