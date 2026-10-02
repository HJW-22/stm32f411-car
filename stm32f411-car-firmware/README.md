# stm32f411-car-firmware

STM32F411 校赛小车扩展板的固件工程。

| | |
|---|---|
| **主控** | WeAct MiniSTM32F4x1（STM32F411CEU6, 512K Flash / 128K RAM）|
| **板子** | `桌面\stm32f411-signal-flow\`（已打样）|
| **工具链** | VS Code + **EIDE** + arm-none-eabi-gcc 15.2.1 + OpenOCD 0.12.0 |
| **框架** | STM32Cube HAL（`drivers/` 来自 WeAct 官方 SDK）|
| **时钟** | **HSE 25 MHz** → PLLM=25 / PLLN=200 / PLLP=2 → **SYSCLK 100 MHz** |

> 🔴 **HSE 是 25 MHz 不是 8 MHz** —— WeAct 官方 6 个 F411 例程的 `.ioc` 全是 `HSE=25000000`，
> SDK 里的 `CrystalsChangeTo8Mhz.bat` 也说明默认是 25 MHz。
> `硬件手册.md` §8.2 写的 8 MHz 是错的，已订正。

## 快速开始

> ### 当前验证状态（说实话版）
>
> | 环节 | 状态 |
> |---|---|
> | 编译器 / 链接 / 产物 | ✅ **已验证**（0 error / 0 warning，.elf/.hex/.bin 都出来了）|
> | **烧录到板子** | ❓ **未验证** —— 板子还在打样，ST-Link 也没接 |
> | 串口输出 / 电机 / 编码器 | ❓ **未验证** —— 同上 |
>
> **所以下面写的烧录命令是"照理应该能用"，不是"已经试过"。** 板子到了先跑 S1（见 `备赛路线图.md`）。

### 1. 命令行（已验证可用）
```powershell
cd $env:USERPROFILE\Desktop\stm32f411-car-firmware
powershell -ExecutionPolicy Bypass -File build.ps1          # 构建
powershell -ExecutionPolicy Bypass -File build.ps1 -Flash   # 构建 + 烧录
powershell -ExecutionPolicy Bypass -File build.ps1 -Clean   # 清理
```
> ⚠️ 本机是 **Windows PowerShell 5.1**，**没有 `pwsh` 7**，所以用 `powershell` 而不是 `pwsh`。
> `build.ps1` 存成 **UTF-8 with BOM** —— PS 5.1 按 ANSI 读无 BOM 的脚本会把中文注释读成乱码导致语法错误，
> **改这个文件时请保持 BOM**。

**实测的构建结果**：
```
   text    data     bss     dec     hex
  24932     476    3668   29076    7194   stm32f411-car-firmware.elf
  → .bin 24.8 KB   .hex 69.9 KB   （512 KB Flash 用了 4.9%）
  0 error  0 warning
```
> 这是**编译结果**，不代表已经在硬件上跑通。

### 2. 用 EIDE
```
用 VS Code 打开 stm32f411-car-firmware.code-workspace
→ EIDE 侧边栏会自动识别工程（.eide/eide.json 已配好）
→ 首次使用在 EIDE 设置里把工具链路径指到：
     %USERPROFILE%\.embedded\tools\xpack-arm-none-eabi-gcc-15.2.1-1.1
     %USERPROFILE%\.embedded\tools\xpack-openocd-0.12.0-7
+ 在 EIDE 里选一次 "OpenOCD" 作为烧录器
→ Ctrl+Shift+B 构建；任务面板选 "flash (ST-Link)" 烧录
```

### 3. 调试
VS Code 调试面板选 **"OpenOCD + ST-Link (SWD)"**，会自动先构建再停在 `main`。

### 4. 工具链位置（别删）
```
%USERPROFILE%\.embedded\tools\
├── xpack-arm-none-eabi-gcc-15.2.1-1.1\   ← 编译器 1.49 GB
└── xpack-openocd-0.12.0-7\               ← 烧录/调试器 8 MB
```

## 文件说明

| 文件 | 作用 |
|---|---|
| **`src/board.h`** | ⭐ **引脚映射唯一真相源** —— 与 `硬件手册.md` §2.5/§13.6 和 `信号流图.md` 的 76 网络对齐。改板先改这里 |
| `src/main.c` | 时钟 / TIM2 四路 PWM / ADC / 主循环 |
| `src/bsp.c` | USART1 115200 + `printf` 重定向 + 心跳 + 毫秒时基 |
| **`src/key_check.c`** | 🔴 **PA0 / WeAct KEY 守卫**（硬件手册 §2.3 要求的上电自检 + 运行中复查）|
| `src/syscalls.c` | newlib 系统调用桩（`_write` 之外的那些，消告警 + 给 malloc 提供 `_sbrk`）|
| `src/main.h` | CubeMX 惯例的入口头文件，只是转发到 `board.h` |
| `src/stm32f4xx_it.c` | 中断向量实现（含 `SysTick_Handler` → `HAL_IncTick()`）|
| `STM32F411CEUx_FLASH.ld` | 链接脚本（512K Flash / 128K RAM）|
| `build.ps1` | 命令行构建/烧录（UTF-8 **BOM**）|
| `.eide/` `.vscode/` | EIDE + Cortex-Debug 配置，已指向本机工具链 |
| `drivers/` | CMSIS + STM32F4xx HAL 驱动（v1.8.x，99 头文件 / 94 源文件，只编 21 个用到的）|

> 💡 **加外设时**：往 `build.ps1` 的 `$HAL_SRCS` 里加一行对应的 `stm32f4xx_hal_xxx.c`，
> 并从 `.eide/eide.json` 的 `excludeList` 里把那条删掉。

## 引脚速查（详见 `src/board.h`）

```
PA0 右电机 IN2 (TIM2_CH1) ⚠与KEY共用   PA8  TFT RES
PA1 右电机 IN1 (TIM2_CH2)              PA9  BT_TX  (USART1_TX)
PA2 左电机 IN2 (TIM2_CH3)              PA10 BT_RX  (USART1_RX)
PA3 左电机 IN1 (TIM2_CH4)              PA11 ESP_TX (USART6_TX)
PA4 循迹 OUT (ADC1_IN4)                PA12 ESP_RX (USART6_RX)
PA5 循迹 AD0                           PA15 ESP_RST
PA6 循迹 AD1                           PB0  ADC_KEY (ADC1_IN8)
PA7 循迹 AD2                           PB1  BAT_ADC (ADC1_IN9)
PB2  WS2812B DIN                       PB8  I2C1_SCL
PB3  VL53 XSHUT                        PB9  I2C1_SDA
PB4  ENC_L_A (TIM3_CH1)                PB10 BUZZER
PB5  ENC_L_B (TIM3_CH2)                PB12 TFT CS
PB6  ENC_R_A (TIM4_CH1)                PB13 TFT SCK (SPI2)
PB7  ENC_R_B (TIM4_CH2)                PB14 TFT DC
PB15 TFT MOSI (SPI2)                   PC13 WeAct 板载 LED（低有效）
```

## 下一步（v0.2）

- [ ] TIM3 / TIM4 编码器（`IC1F=IC2F=0x0F`，见 `硬件手册.md` §8.4）
- [ ] 循迹 8 通道读取（PA4–PA7，4 IO 读 8 通道）
- [ ] I²C1：BMI270（需先传 8 KB 配置文件）+ VL53L1X
- [ ] TFT ST7789（SPI2 + DMA1 Stream4）
- [ ] WS2812B bit-bang（PB2）
- [ ] 速度环 / 位置环 PID
- [ ] 蓝牙 / WiFi 调参协议
- [ ] 🔴 堵转保护：PWM 满占空比但编码器 200 ms 无计数变化 → 降占空比

## ⚠️ 硬件约束（写代码时必须遵守）

| 约束 | 说明 |
|---|---|
| **PA0 = WeAct KEY** | 任何时候不要把 PA0 配置成开漏；上电自检已实现；运行中每 20 ms 复查 |
| **5V 脚已断开** | WeAct 焊盘 18/40 悬空，3.3 V 由焊盘 20/38 供 —— 不要再往 5V 脚送电 |
| **PA13/PA14 = SWD** | 不要当普通 IO 用 |
| **PC0–PC12 不存在** | F411CE 是 LQFP48，只有 PC13/14/15 |
| **PC14/PC15** | 接在 H3 排针上；**不要开 LSE**，否则冲突 |
| **电机方向** | 09-26 起 `CN3/CN4` 的 1/6 脚与 OUT1/OUT2 对应**翻转**过 —— 同一 PWM 符号下转向与旧版相反，左右都要取反 |
