# =============================================================================
#  STM32F411 小车固件 —— 命令行构建 / 烧录
#
#  用法:  powershell -ExecutionPolicy Bypass -File build.ps1
#         powershell -ExecutionPolicy Bypass -File build.ps1 -Flash
#         powershell -ExecutionPolicy Bypass -File build.ps1 -Clean
#
#  兼容 Windows PowerShell 5.1（本机没有 pwsh 7）
#  不依赖 EIDE —— EIDE 出问题时也能构建
#
#  ⚠️ PowerShell 变量名不区分大小写！别把局部变量叫 $out（会覆盖输出目录 $OUT）
# =============================================================================
param(
    [switch]$Flash,
    [switch]$Clean,
    [string]$Target = "Debug"
)

$ErrorActionPreference = "Continue"     # 原生程序的 stderr 不该中断脚本
$root = Split-Path -Parent $MyInvocation.MyCommand.Path
Set-Location $root

$GCCDIR = Join-Path $env:USERPROFILE ".embedded\tools\xpack-arm-none-eabi-gcc-15.2.1-1.1\bin"
$OCDDIR = Join-Path $env:USERPROFILE ".embedded\tools\xpack-openocd-0.12.0-7"
$CC     = Join-Path $GCCDIR "arm-none-eabi-gcc.exe"
$OBJCPY = Join-Path $GCCDIR "arm-none-eabi-objcopy.exe"
$SIZE   = Join-Path $GCCDIR "arm-none-eabi-size.exe"
$OCD    = Join-Path $OCDDIR "bin\openocd.exe"
$OCDSCR = Join-Path $OCDDIR "openocd\scripts"

if (-not (Test-Path $CC))  { Write-Host "找不到编译器: $CC" -ForegroundColor Red; exit 1 }
if (-not (Test-Path $OCD)) { Write-Host "找不到 OpenOCD: $OCD" -ForegroundColor Red; exit 1 }

$OUTDIR = Join-Path $root "build\$Target"
if ($Clean) {
    if (Test-Path (Join-Path $root "build")) { Remove-Item -Recurse -Force (Join-Path $root "build") }
    Write-Host "已清理 build\" -ForegroundColor Green
    exit 0
}
New-Item -ItemType Directory -Force -Path $OUTDIR | Out-Null

# ---------------------------------------------------------------- 编译参数
$CPUFLAGS = @("-mcpu=cortex-m4", "-mthumb", "-mfpu=fpv4-sp-d16", "-mfloat-abi=hard")
$INC = @(
    "-Isrc",
    "-Idrivers/CMSIS/Include",
    "-Idrivers/CMSIS/Device/ST/STM32F4xx/Include",
    "-Idrivers/STM32F4xx_HAL_Driver/Inc",
    "-Idrivers/STM32F4xx_HAL_Driver/Inc/Legacy",
    "-Idrivers/BSP/vl53l1x",
    "-Idrivers/BSP/bmi270"
)
$DEF    = @("-DUSE_HAL_DRIVER", "-DSTM32F411xE")
$OPT    = @("-Og", "-g3", "-gdwarf-2")
$WARN   = @("-Wall", "-fdata-sections", "-ffunction-sections", "-std=gnu11")
$CFLAGS = $CPUFLAGS + $OPT + $DEF + $INC + $WARN

# ---------------------------------------------------------------- 源文件
# 只编译用到的 HAL 模块（全编 94 个太慢）。加外设时往 $HAL_SRCS 里加一行。
$HAL_SRCS = @(
    "stm32f4xx_hal.c",
    "stm32f4xx_hal_cortex.c",
    "stm32f4xx_hal_dma.c",
    "stm32f4xx_hal_dma_ex.c",
    "stm32f4xx_hal_exti.c",
    "stm32f4xx_hal_flash.c",
    "stm32f4xx_hal_flash_ex.c",
    "stm32f4xx_hal_flash_ramfunc.c",
    "stm32f4xx_hal_gpio.c",
    "stm32f4xx_hal_pwr.c",
    "stm32f4xx_hal_pwr_ex.c",
    "stm32f4xx_hal_rcc.c",
    "stm32f4xx_hal_rcc_ex.c",
    "stm32f4xx_hal_tim.c",
    "stm32f4xx_hal_tim_ex.c",
    "stm32f4xx_hal_uart.c",
    "stm32f4xx_hal_i2c.c",
    "stm32f4xx_hal_i2c_ex.c",
    "stm32f4xx_hal_spi.c",
    "stm32f4xx_hal_adc.c",
    "stm32f4xx_hal_adc_ex.c"
)

$srcs = @()
$srcs += Get-ChildItem -Path "src" -Filter *.c -File | ForEach-Object { $_.FullName }
foreach ($h in $HAL_SRCS) { $srcs += (Join-Path $root "drivers\STM32F4xx_HAL_Driver\Src\$h") }

# --- BSP 组件：VL53L1X 官方 ULD（ST 原版 C 代码，见 drivers/BSP/vl53l1x/README-BSP.md）---
$BSP_SRCS = @(
    "vl53l1_api.c",
    "vl53l1_api_core.c",
    "vl53l1_api_calibration.c",
    "vl53l1_api_debug.c",
    "vl53l1_api_preset_modes.c",
    "vl53l1_api_strings.c",
    "vl53l1_core.c",
    "vl53l1_core_support.c",
    "vl53l1_error_strings.c",
    "vl53l1_register_funcs.c",
    "vl53l1_silicon_core.c",
    "vl53l1_wait.c",
    "vl53l1_platform.c"
)
foreach ($b in $BSP_SRCS) { $srcs += (Join-Path $root "drivers\BSP\vl53l1x\$b") }

# --- BSP 组件：BMI270 官方 SensorAPI（Bosch，drivers/BSP/bmi270/）---
$BSP2_SRCS = @(
    "bmi270.c",
    "bmi2.c"
)
foreach ($b in $BSP2_SRCS) { $srcs += (Join-Path $root "drivers\BSP\bmi270\$b") }

Write-Host ""
Write-Host "=== STM32F411 小车固件 ===" -ForegroundColor Cyan
Write-Host "编译器 : $CC"
Write-Host "源文件 : $($srcs.Count) 个"
Write-Host "输出   : $OUTDIR"
Write-Host ""

$LOG = Join-Path $env:TEMP "fwbuild.log"

# ---------------------------------------------------------------- 编译
$objs = @()
$n = 0
$fail = 0
foreach ($s in $srcs) {
    $n++
    $rel = $s.Substring($root.Length + 1)
    $oname = ($rel -replace '[\\/:]', '_') + ".o"
    $objPath = Join-Path $OUTDIR $oname
    Write-Progress -Activity "编译" -Status "$n / $($srcs.Count)  $rel" -PercentComplete (($n * 100) / $srcs.Count)

    $gargs = $CFLAGS + @("-c", $s, "-o", $objPath)
    & $CC @gargs > $LOG 2>&1
    $code = $LASTEXITCODE
    $txt = Get-Content $LOG -Raw -ErrorAction SilentlyContinue

    if ($code -ne 0) {
        Write-Host ""
        Write-Host "  编译失败: $rel" -ForegroundColor Red
        ($txt -split "`r?`n") | Where-Object { $_ -match "error" } | Select-Object -First 8 |
            ForEach-Object { Write-Host "      $_" -ForegroundColor DarkYellow }
        $fail++
    } else {
        $objs += $objPath
        $wc = (($txt -split "`r?`n") | Where-Object { $_ -match "warning:" }).Count
        if ($wc -gt 0) { Write-Host ("  [{0} 警告] {1}" -f $wc, $rel) -ForegroundColor DarkGray }
    }
}
Write-Progress -Activity "编译" -Completed
if ($fail -gt 0) { Write-Host ""; Write-Host "有 $fail 个文件编译失败" -ForegroundColor Red; exit 1 }

# ---------------------------------------------------------------- 汇编启动文件
Write-Host "汇编启动文件 ..."
$startObj = Join-Path $OUTDIR "startup_stm32f411xe.o"
$asmArgs = $CPUFLAGS + @("-x", "assembler-with-cpp", "-c", "src\startup_stm32f411xe.s", "-o", $startObj)
& $CC @asmArgs > $LOG 2>&1
if ($LASTEXITCODE -ne 0) {
    Write-Host "启动文件汇编失败:" -ForegroundColor Red
    Get-Content $LOG | Select-Object -First 15 | ForEach-Object { Write-Host "   $_" }
    exit 1
}

# ---------------------------------------------------------------- 链接
$ELF = Join-Path $OUTDIR "stm32f411-car-firmware.elf"
$MAP = Join-Path $OUTDIR "stm32f411-car-firmware.map"
Write-Host "链接 ..."
$linkArgs = $CPUFLAGS + $objs + @($startObj) + @(
    "-T", "STM32F411CEUx_FLASH.ld",
    "--specs=nosys.specs", "--specs=nano.specs",
    "-u", "_printf_float",
    "-Wl,-Map=$MAP,--gc-sections",
    "-lm",
    "-o", $ELF
)
& $CC @linkArgs > $LOG 2>&1
if ($LASTEXITCODE -ne 0) {
    Write-Host "链接失败:" -ForegroundColor Red
    Get-Content $LOG | Select-Object -First 25 | ForEach-Object { Write-Host "   $_" }
    exit 1
}
$linkWarn = Get-Content $LOG -ErrorAction SilentlyContinue
if ($linkWarn) { $linkWarn | Select-Object -First 10 | ForEach-Object { Write-Host "   $_" -ForegroundColor DarkGray } }

# ---------------------------------------------------------------- 产物
& $OBJCPY -O ihex   $ELF (Join-Path $OUTDIR "stm32f411-car-firmware.hex")
& $OBJCPY -O binary $ELF (Join-Path $OUTDIR "stm32f411-car-firmware.bin")

Write-Host ""
Write-Host "=== 构建成功 ===" -ForegroundColor Green
& $SIZE $ELF
Write-Host ""
Get-ChildItem $OUTDIR -File | Where-Object { $_.Extension -in ".elf", ".hex", ".bin" } | ForEach-Object {
    Write-Host ("  {0,-34} {1,8:N1} KB" -f $_.Name, ($_.Length / 1KB))
}

# ---------------------------------------------------------------- 烧录
if ($Flash) {
    Write-Host ""
    Write-Host "=== 烧录 (ST-Link / SWD) ===" -ForegroundColor Cyan
    $ocdArgs = @(
        "-s", $OCDSCR,
        "-f", "interface/stlink.cfg",
        "-f", "target/stm32f4x.cfg",
        "-c", "program `"$ELF`" verify reset exit"
    )
    & $OCD @ocdArgs
    if ($LASTEXITCODE -ne 0) { Write-Host "烧录失败 —— 检查 ST-Link 是否插好" -ForegroundColor Red; exit 1 }
    Write-Host "烧录完成" -ForegroundColor Green
}
