# stm32f411-car-firmware

STM32F411 校赛小车扩展板的固件工程。**板子已焊完装车，车已经在跑。**

> **状态**：🔴 活跃 · **读者**：都 · 最后核对 **2026-10-04**
> 项目总入口 → `../README.md` ｜ 当前卡在哪 → `../看板/待办.md` ｜ 代码结构 → `../交接/控制架构.md`

| | |
|---|---|
| **主控** | WeAct MiniSTM32F4x1（STM32F411CEU6 · 512K Flash / 128K RAM）|
| **板子** | 自己画的扩展板，见 `../硬件/`（**已打样、已焊完**）|
| **工具链** | VS Code + EIDE + **arm-none-eabi-gcc 15.2.1** + OpenOCD 0.12.0 |
| **框架** | STM32Cube HAL（`drivers/` 来自 WeAct 官方 SDK）|
| **时钟** | HSE **25 MHz** → PLLM=25 / PLLN=200 / PLLP=2 → **SYSCLK 100 MHz** |
| **调度** | 自制统一调度器（`sched.c`，1 ms 时基）：速度环 10 ms · 巡线环 10 ms · 转向环 10 ms · 行为状态机 20 ms · 遥测 1 s |

> 🔴 **HSE 是 25 MHz 不是 8 MHz** —— WeAct 官方 6 个 F411 例程的 `.ioc` 全是 `HSE=25000000`。
> `../硬件/硬件手册.md` §8.2 写的 8 MHz 是错的，已订正。

---

## 一、当前状态（说实话版）

| 环节 | 状态 |
|---|---|
| 编译 / 链接 / 产物 | ✅ 0 error / 0 warning |
| **烧录到板子** | ✅ **已验证**（自制 Horco CMSIS-DAP，读到 `device id = 0x10006431`）|
| 串口输出 / 遥测 | ✅ 每秒一行，走 ESP8266 TCP |
| 电机 / 编码器 | ✅ 方向与死区已标定（死区 **0.42**）|
| 速度环 / 巡线环 / 转向环 | ✅ 三个环全部收敛，`E` 表「超预算 0、迟到 0」|
| 外设 | ✅ 8 路灰度 · BMI270 · VL53L1X · ST7789 · WS2812B · 四键 · 蜂鸣器 · ESP8266 全部验收通过 |
| 🔴 **当前阻塞** | **「车走不动」** —— 占空比给到 0.80、电池 12.08 V，但编码器读数恒为 0 |

> 排查方案（**含一条 10 秒就能排除的"假设 C"**）→ `../看板/待查-车走不动.md`

---

## 二、构建与烧录

### 🖱️ 推荐：图形化，点一下（EIDE）

```
① VS Code 打开 stm32f411-car-firmware.code-workspace
② 侧边栏 EIDE → Build（或 Ctrl+Shift+B）    ← 编译
③ 侧边栏 EIDE → Upload（或工具栏 ⚡ 图标）   ← 烧录
```

> ✅ **2026-10-04 已把 `.eide/eide.yml` 修好**（之前"点一下"会报错）：
>
> | 修了什么 | 之前 | 现在 |
> |---|---|---|
> | 排除参考例程 | ❌ 会去编 `_参考-SimpleRanging-main.c` → `X-NUCLEO-53L1A1.h: No such file` | ✅ 已加进 `excludeList` |
> | 补 BSP 头文件路径 | ❌ 缺 `drivers/BSP/vl53l1x`、`drivers/BSP/bmi270` → `imu.c`/`tof.c` 编不过 | ✅ 已加 |
> | 烧录器 | ❌ 过期模板 `stlink` + `stm32f1x` | ✅ `cmsis-dap` + `stm32f4x` |
> | 输出目录 | ⚠️ 与 `build.ps1` **共用 `build/Debug`**，但浮点 ABI 不同（`softfp` vs `hard`）→ 交叉编译会链接失败 | ✅ EIDE 改用 `build-eide/`，两边互不污染 |
>
> ⚠️ **若 EIDE 的 OpenOCD 认不出你的自制 DAP**（它是自定义 VID/PID `0xFAED:0x4873`，
> 而 EIDE 只按默认搜索）→ 用下面的 `烧录.bat`。
>
> 该配置已随 `.gitignore` 放开一起**进版本库**了，换电脑/重新 clone 不会丢。

### 🖱️ 兜底：双击 `烧录.bat`

**双击 `烧录.bat`** 即可（= `flash-dap.ps1`，带自制 DAP 的 VID/PID）。
建议右键 →「发送到 → 桌面快捷方式」，以后桌面点一下。

### ⌨️ 命令行（可选）

```powershell
cd $env:USERPROFILE\Desktop\Harness\stm32f411-car-firmware

powershell -ExecutionPolicy Bypass -File build.ps1                    # 只编译
powershell -ExecutionPolicy Bypass -File build.ps1 -Clean             # 清理
powershell -ExecutionPolicy Bypass -File flash-dap.ps1                # 编译好的 .elf → 烧录
powershell -ExecutionPolicy Bypass -File flash-dap.ps1 -OnlyConnect   # 只连不烧（确认认得出芯片）
```

> ⚠️ `flash-dap.ps1` 的参数只有 `-File` / `-Target` / `-OnlyConnect` / `-Speed` / `-Interface`，
> **没有 `-Flash`** —— 它默认就是"烧录"。

### ⚠️ 本机五个坑（都踩过）

| 坑 | 说明 |
|---|---|
| **只有 Windows PowerShell 5.1，没有 `pwsh` 7** | 所以用 `powershell` 而不是 `pwsh` |
| **`.ps1` 必须存成 UTF-8 with BOM** | PS 5.1 按 ANSI 读无 BOM 的脚本 → 中文注释变乱码 → 语法错误。**改这些文件时保持 BOM** |
| **不要改 `build.ps1` 里的工具链路径** | 它写死了 `%USERPROFILE%\.embedded\tools\...`，换路径就建**目录联接**，别改文件（一改就容易丢 BOM）|
| **自制 DAP 要指定 VID/PID** | `-c "cmsis_dap_vid_pid 0xFAED 0x4873"`（已固化进 `flash-dap.ps1`）|
| **EIDE 的输出目录是 `build-eide/`** | 与 `build.ps1` 的 `build/` 分开 —— 两边浮点 ABI 不同，**共用目录会链接失败**。清缓存时两个都要清 |
| **两个构建器都要维护同一份源文件清单** | `build.ps1` 用显式清单（`$HAL_SRCS`/`$BSP_SRCS`），EIDE 靠 `eide.yml` 的 `srcDirs` + `excludeList`。**加新 .c 文件时两边都要改**，否则一个能编一个编不过 |

### 工具链位置（别删）

```
%USERPROFILE%\.embedded\tools\
├── xpack-arm-none-eabi-gcc-15.2.1-1.1\   ← 编译器 1.49 GB
└── xpack-openocd-0.12.0-7\               ← 烧录/调试器 8 MB
```

---

## 三、源码地图（`src/`，自写部分约 4000 行）

### 底层

| 文件 | 行数 | 作用 |
|---|---|---|
| **`board.h`** | 102 | ⭐ **引脚映射唯一真相源** —— 与 `../硬件/硬件手册.md` §2.5/§13.6 和 `信号流图.md` 的 76 网络对齐。**改板先改这里** |
| `main.c` | 1126 | 时钟 / TIM2 四路 PWM / ADC / **命令解析** / 任务表 / 遥测 |
| `bsp.c` | 307 | USART 环形缓冲 + `printf` 重定向 + 毫秒时基 + DWT |
| `sched.c` | 91 | 统一调度器（周期 / 预算 / 超预算计数，`E` 命令打印）|
| `syscalls.c` | 34 | newlib 桩（消告警 + 给 malloc 提供 `_sbrk`）|
| `stm32f4xx_it.c` | — | 中断向量（`SysTick_Handler` → 心跳灯 + 时基）|

### 控制环

| 文件 | 行数 | 作用 |
|---|---|---|
| `encoder.c` | 106 | TIM3/TIM4 四倍频，1456 counts/rev |
| `speed.c` | 272 | 速度环：PI + 前馈 + 抗积分饱和 + 目标斜坡 + **堵转保护**（400 ms）|
| `track.c` | 269 | 巡线环：8 路灰度 → 位置 → PID → 差速；含黑匣子与扫参 |
| `turn.c` | 81 | 定角转弯（陀螺 + 编码器预测）|
| `imu.c` | 188 | BMI270（100 Hz；⚠️ `gyr.bwp` 未设 —— 见 `../交接/约束台账.md`）|
| `tof.c` | 202 | VL53L1X（轮询，50 ms 预算 / 100 ms 周期）|

### 行为与交互

| 文件 | 行数 | 作用 |
|---|---|---|
| `auto.c` | 110 | 自动避障（按编码器里程转向）|
| `finish.c` | 318 | 终点判断 + 自动往返（**卡在防卡判据，已被闭环赛道替代**）|
| `blackbox.c` | 127 | 黑匣子（100 Hz 记录，`O D` 倾倒）|
| `hmi.c` | 256 | TFT ST7789 + WS2812B（`PB2` 必须直写 `BSRR`）|
| `heartbeat.c` | 72 | PC13 心跳灯（**在 SysTick 中断里**，主循环卡住也能看出中断活着）|
| `esp8266.c` | 334 | ESP8266 AT 驱动（3 s 预算 + 环形缓冲，**不再阻塞控制环**）|
| `esp_diag.c` | 28 | ESP 诊断辅助 |
| `wifi_config.h` | 49 | ⚠️ **换环境只改这一个文件**：SSID / 密码 / PC 的 IP |

> 💡 **加外设时**：往 `build.ps1` 的 `$HAL_SRCS` 加一行对应的 `stm32f4xx_hal_xxx.c`，
> 并从 `.eide/eide.json` 的 `excludeList` 里把那条删掉。

---

## 四、PC 端工具（`tools/`）

| 文件 | 作用 |
|---|---|
| `pc_web.py` + `web/index.html` | **网页控制台**（默认锁定 · 急停常驻 · 关页面自动发 `X`）|
| `pc_tcp.py` | 命令行 TCP 客户端（⚠️ 与 `pc_web.py` 互斥，都占 8080）|
| `tune.py` | 调参数据可视化 |
| `linetest.py` | 巡线数据 / `--sweep` 扫参 |
| `bb.py` | 黑匣子数据解析 |
| `turntest.py` | 转弯数据分析 |
| `steptest.ps1` | 阶跃响应测试 |

```powershell
python tools\pc_web.py     # 然后浏览器开网页控制台
```

> ⚠️ **换网络后要做两件事**：① 改 `stm32f411-car-firmware/src/wifi_config.h` ② 加防火墙放行 8080 端口
> （`New-NetFirewallRule -LocalPort 8080 -Action Allow`，需管理员）

---

## 五、引脚速查

**以 `src/board.h` 为准**（这里只是方便扫一眼）：

```
PA0 右电机 IN2 (TIM2_CH1)              PA8  TFT RES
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
PB15 TFT MOSI (SPI2)                   PC13 心跳灯（低有效）
```

---

## 六、硬件约束（写代码时必须遵守）

| 约束 | 说明 |
|---|---|
| **`PA0` = 右电机 IN2** | WeAct 板载 `KEY` 按键**已被物理拆除**（`key_check.c` 已移除）—— 别再写读键逻辑 |
| **`5V` 脚已断开** | WeAct 焊盘 18/40 悬空，3.3 V 由焊盘 20/38 供 —— 不要再往 5V 脚送电 |
| **`PA13`/`PA14` = SWD** | 不要当普通 IO 用 |
| **`PC0`–`PC12` 不存在** | F411CE 是 LQFP48，只有 PC13/14/15 |
| **`PC14`/`PC15`** | 接在 H3 排针上；**不要开 LSE**，否则冲突 |
| **电机方向** | 09-26 起 `CN3`/`CN4` 的 1/6 脚与 OUT1/OUT2 对应**翻转**过 —— 同一 PWM 符号下转向与旧版相反，左右都要取反（`MOT_R_INVERT`）|
| **`CN3`/`CN4` 必须用反相线** | MG513X 实物线序与详情页相反；**换成普通直连线会烧编码器** |

> 完整约束（325 条，五态分区）→ `../交接/约束台账.md`

---

## 七、这个目录下的文档

| 文件 | 说明 |
|---|---|
| `README.md` | 你在这里（构建 / 烧录 / 源码地图 / 引脚 / 约束）|
| `固件说明.md` | **读代码导览** —— 10 分钟搞清结构和"为什么这么写"（v0.4）|
| `CHANGELOG.md` | ⚫ **只记到 v0.4**；此后版本历史以 `git log --oneline` 为准 |

> 曾经在这里、已移走的：`备赛路线图.md` → `../归档/2026-09/`（S0–S8 已完成）·
> `从标准库到HAL-按你已有的代码对照.md` → `../手册/从标准库到HAL-对照.md`（学习对照，不是维护文档）
