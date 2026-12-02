# stm32f411-car-firmware

STM32F411 校赛小车扩展板的固件工程。**板子已焊完装车，车已经在跑。**

> **状态**：🔴 活跃 · **读者**：都 · 最后核对 **2026-10-10（换到学校环境 · 构建链修复）**
> 项目总入口 → `../README.md` ｜ 当前卡在哪 → `../看板/待办.md` ｜ 代码结构 → `../交接/控制架构.md`

| | |
|---|---|
| **主控** | WeAct MiniSTM32F4x1（STM32F411CEU6 · 512K Flash / 128K RAM）|
| **板子** | 自己画的扩展板，见 `../硬件/`（**已打样、已焊完**）|
| **工具链** | VS Code + **EIDE** + OpenOCD 0.12.0<br>构建/烧录用 **xPack arm-none-eabi-gcc 15.2.1**（`%USERPROFILE%\.embedded\tools\`）—— ⚠️ 文档以前写"EIDE 自带的 GCC 10.2.1"，**是错的**（`%USERPROFILE%\.eide\tools` 现在是空的）|
| **框架** | STM32Cube HAL（`drivers/` 来自 WeAct 官方 SDK）|
| **时钟** | HSE **25 MHz** → PLLM=25 / PLLN=200 / PLLP=2 → **SYSCLK 100 MHz** |
| **调度** | 自制统一调度器（`sched.c`，1 ms 时基）：速度环 10 ms · 巡线环 10 ms · 转向环 10 ms · 行为状态机 20 ms · 遥测 1 s |

> 🔴 **HSE 是 25 MHz 不是 8 MHz** —— WeAct 官方 6 个 F411 例程的 `.ioc` 全是 `HSE=25000000`。
> `../硬件/硬件手册.md` §8.2 写的 8 MHz 是错的，已订正。

---

## 一、2026 年 10 月固件状态

以下保留当时的上车基线。近期试跑、车端档位和串口环境见 [上车交接](../交接/现状.md#2026-11-30-回线试跑与冲刺档交接)，车载操作见 [自动赛的两个车载档位](#自动赛的两个车载档位)。

| 环节 | 状态 |
|---|---|
| 编译 / 链接 / 产物 | ✅ 0 error / 0 warning |
| **烧录到板子** | ✅ **已验证**（自制 Horco CMSIS-DAP，读到 `device id = 0x10006431`）|
| 串口输出 / 遥测 | ✅ 每秒一行，走 ESP8266 TCP |
| 电机 / 编码器 | ✅ 方向与死区已标定（死区 **0.42**）|
| 速度环 / 巡线环 / 转向环 | ✅ 三个环全部收敛，`E` 表「超预算 0、迟到 0」|
| 🔴 **巡线基础速度默认值** | **`s_base = 0.25f`**（`track.c:63`）⇒ **上电就是 0.25 m/s**。实测调好的 **0.45（最稳）/ 0.58（最快）要在上电后自己发 `G S`**（或网页"预设"）—— 这条以前**一处都没写过** |
| **自主行为（P2–P6）** | ✅ 全部已实现并上过车：十字全黑带锁航向直穿 · 数黑横带自停 · **脱线找回**（0.45 一圈 22.9 s、找回 4/4）· `G 1` 一键跑整圈 · **七段绕行避障**（2026-10-07 实车不碰障碍）。⚠️ 文档以前把这些写成"未开始"，2026-10-10 已按代码改正 |
| **转向限幅 / 斜率** | ✅ **自动跟基础速度成比例**（`0.9 × base` / `36 × base`）—— 不是待办，别再"提速前必改" |
| 外设 | ✅ 8 路灰度 · BMI270 · VL53L1X · ST7789 · WS2812B · 四键 · 蜂鸣器 · ESP8266 全部验收通过 |
| ✅ **当前阻塞** | **无**。原「车走不动」2026-10-04 已结案：根因是**防撞保护锁死**（`TOF` 一帧 < 250 mm 就置 `s_wall_stop`，此后每拍 `motor_drive(0,0)`），发 **`A C`** 解锁。⚠️ **缺陷本身未修** |
| ✅ **网页调参** | **三环链路 2026-10-04 已真车实测**（速度环 `V` + `Q` 回读；巡迹 `G K`/`G S`；转向 `J C`/`Y 90`）。`G K`/`G S`/`A W`/`A P`/`Q B` 的**无参形式都是纯查询**；转向环参数**可在线改**（`M C/T/O/P`）|
| ✅ **遥控 / 驾驶** | **唯一通道 = 无线烧录器（DAP）的虚拟串口 COM7**：`python tools\bt_drive.py --port COM7 --baud 115200`。**网页不管驾驶**（驾驶卡片已删）—— WiFi 只做调试（允许慢/卡）|
| ✅ **看门狗 / 上锁** | `g_wd_ms` 默认 **1000 ms**（`M W <ms>` 可调，0=关）+ 斜坡 `M Z <ms>` 150 ms + neutral-first 上锁（只认中位）。**只管串口来的动力命令**；WiFi 不受管、上锁也不拦 WiFi。`G W` 在拦截清单里 |
| ⚠️ **本机环境（2026-10-10）** | **DAP 没插**（只有 `COM1`）⇒ 暂时不能烧录/遥控；网络已换成**手机热点**（`wifi_config.h` 还是老家的 `Home`/`192.168.6.x`，**要重配 5 个值**）|

> 排查记录（已结案，留档）→ `../归档/2026-10/2026-10-05-待查-车走不动-2026-10-05.md`；防撞缺陷 → `../交接/约束台账.md` 的 `0-6`；网页调参对账表 → `tools/黑匣子格式.md` 与 `../交接/命令速查.md`

---

## 二、构建与烧录

### 自动赛的两个车载档位

1. KEY1 用实体键载入已保存的稳妥档。KEY2 载入同一份参数并开启冲刺，只调巡线速度，正式避障共用 KEY1 配置。停车时发 `F` 查看档位，Wi-Fi 试跑只用 `F T 2` 载入 KEY2 到 RAM，试跑期间 KEY1 写入锁定到重启。完整命令见[稳妥与冲刺档发车](../交接/协作协议.md#稳妥与冲刺档发车)。
2. 上电后按 KEY1 或 KEY2 选档。每次选档都在静止时执行 IMU 零偏标定。把灰度探头摆到黑线上，看到 `KEY4 起跑` 后按 KEY4。选档后 10 秒无按键操作会取消待发车，退回当前参数页。防撞显示 `WALL STOP` 时，移开障碍后用串口 `A C` 清除停车标志。KEY3 暂时空置。
3. 选中已保存档位后，ESP 保持复位，重新上电可恢复网页调参。停车后可用 DAP 串口发 `F` 查看本地赛用状态、`I` 查看标定、`G` 查看灰度、`E` 查看调度、`O S` 查看黑匣子状态，或发 `O D` 导出已有记录。

`M X 0` 关闭到数停车，继续统计横带并在十字锁定航向。只有明确维护稳妥档时，才在非试跑的调试模式下用 `F S 1` 保存整档、`F H 1 <摆角>` 保存摆角或 `F W 1` 关闭已保存的独立 ToF 锁停。KEY1 的有效设置会随档位载入。防撞实际开关以 `F` 的 `LOCAL` 行为准。

屏上 `MX` 是横带进度，`MN0/1/2` 分别统计全白停、启动自旋、启动摆动找线的次数。`MN MODE` 是配置档位，`A` 是当前避障阶段。`TOF` 显示触发阈值。完赛或中止后保留用时、里程、平均速度和计数，成绩页末行显示首个停车原因、起跑后耗时和避障阶段。

KEY1 记录位于内部 Flash 第 7 扇区，普通断电会保留参数。整片擦除会清空档位。刷固件前后比对档位区，再用 `F` 回读。Flash 写入在停车时执行。

### ⌨️ 构建（命令行，增量）

```bat
cd C:\Users\16117\Desktop\Harness\stm32f411-car-firmware
python tools\eide_build.py
```

`eide_build.py` **复刻 EIDE 自己的构建**：读 `build/Debug/compile_commands.json` + `.lnp`，**用 EIDE 工程里那套工具链**（本机实测 = **xPack GCC 15.2.1**）增量编译 ⇒ 产物和 EIDE 点构建**一致**。全量重建加 `--all`（**60 文件 1.6 秒**）。

> ⚠️ 改了 `.eide/eide.yml`（加文件 / 改 include）要先在 EIDE 里构建一次，让它重新生成 `compile_commands.json`。
> 🔴 **2026-10-10 修的两个坑**：① 脚本原来**写死** `%USERPROFILE%\.eide\tools\gcc_arm\...`，而这台机器上
> `%USERPROFILE%\.eide\tools` 是**空的** ⇒ 直接报"找不到 gcc"（现改成按候选列表找 + 兜底扫 `xpack-*`）；
> ② 脚本打 emoji 在 **GBK 控制台**下会 `UnicodeEncodeError` **崩掉**（现脚本内自己 reconfigure 成 UTF-8）。
> ⚠️ 文档以前写"编译器是 EIDE 自带的 GCC **10.2.1**" —— **错**，见 `build/Debug/compiler.log` 第 3 行。

### 🔥 烧录（命令行）

```bat
C:\Users\16117\.embedded\tools\xpack-openocd-0.12.0-7\bin\openocd.exe -s C:\Users\16117\Desktop\Harness\stm32f411-car-firmware -f custom-dap.cfg -f target/stm32f4x.cfg -c "init" -c "program build/Debug/stm32f411-car-firmware.elf verify" -c "reset run" -c "shutdown"
```

| 要点 | 说明 |
|---|---|
| `-s` = **固件根目录** | `custom-dap.cfg` 在那里 |
| 烧 **ELF** | `build/Debug/stm32f411-car-firmware.elf` |
| **退出码 1 正常** | 那是 `shutdown` 的返回；**只认输出里的 `** Verified OK **`** |
| 🔴 烧前确认没有第二个进程占 DAP | 另一个 openocd / EIDE 构建调试会话 ⇒ 会卡在 `** Programming Started **` |

实测 **19 秒**（含 verify）。EIDE 图形化（侧边栏 → 构建 → 烧录到设备）等价。

`.eide/eide.yml` 的烧录配置：

| 项 | 值 |
|---|---|
| `uploadConfigMap.OpenOCD.interface` | `${workspaceFolder}/custom-dap` |
| `uploadConfigMap.OpenOCD.target` | `stm32f4x` |

> 🔴 **EIDE 支持"项目内的 cfg"，但只扫 `.` / `.eide` / `tools` 三个目录**
> ⇒ `custom-dap.cfg`（绑定自制 DAP 的 VID/PID `0xFAED:0x4873`）**必须放项目根**。

### ⚠️ 本机坑（都踩过）

| 坑 | 说明 |
|---|---|
| **只有 Windows PowerShell 5.1，没有 `pwsh` 7** | 所以用 `powershell` 而不是 `pwsh` |
| **`.ps1` 必须存成 UTF-8 with BOM** | PS 5.1 按 ANSI 读无 BOM 的脚本 → 中文注释变乱码 → 语法错误 |
| **自制 DAP 要指定 VID/PID** | `-c "cmsis_dap_vid_pid 0xFAED 0x4873"` —— 已固化进项目根的 `custom-dap.cfg` |
| ✅ **烧录后不用断电** | 固件第一次连接时会**硬复位 ESP**（拉低 RST）⇒ 模块卡在透传也能自己出来。实测 2026-10-05：仅 DAP 复位（只复位 MCU）三次都自己爬回来了（8~9 秒；最慢一次约 3 分钟）|
| 🔴 **`esp_task()` 已改成非阻塞状态机**（2026-10-05，**已验证成功，别再退回**）| 重连期间主循环最长 **7481 µs**、遥测一秒不丢、车还能开（12/12 次热重启一次连上）。见 `../交接/控制架构.md` §2.6 与 `归档/2026-10/2026-10-05-夜间-ESP重连加固与非堵塞.md`。⚠️ （2026-10-04 那版非阻塞改动**失败**过，被退回 `34bb579` —— 所以这条要连带设计一起看，不要只抄"改成非阻塞"）|
| 🔴 **车连不上先查桥接** | `netstat -ano` 看 8080：**有没有多个 LISTENING**（重复起两个桥接会让遥测被分走，看起来像车坏）。**别用 `Get-NetTCPConnection`** —— 它可能被权限拒绝，而"命令失败"不等于"没在监听" |

### 工具链位置（别删）

```
%USERPROFILE%\.embedded\tools\
├── xpack-arm-none-eabi-gcc-15.2.1-1.1\   ← 编译器 1.49 GB
└── xpack-openocd-0.12.0-7\               ← 烧录/调试器 8 MB
```

---

## 三、源码地图（`src/`）

> 源码行数以编辑器显示为准。
> 要知道现在多少行：`(Get-ChildItem src\*.c | Get-Content).Count` 或直接看编辑器状态栏。

### 底层

| 文件 | 作用 |
|---|---|
| **`board.h`** | ⭐ **引脚映射唯一真相源** —— 与 `../硬件/硬件手册.md` §2.5/§13.6 和 `信号流图.md` 的 76 网络对齐。**改板先改这里** |
| `main.c` | 运行时状态 / TIM2 四路 PWM + 电机 / **链路守护** / ADC / `main()`（🔴 2026-10-04 拆分后只剩这些）|
| `cmd.c` | 🔴 **命令解析与分发**：`cmd_handle()` / `parse_sub()` / `parse_count()` / `cmd_help()` / `Q` 一次对账 |
| `task.c` | 🔴 **全部调度任务**（13 个）+ 任务表 `g_tasks[]` + 防撞保护 + 死区自测 + 遥测 |
| `app.h` | 🔴 上面三个文件**共享的内部符号**（`g_duty_l/r`、`g_telemetry`、`failsafe_*`、`motor_*` …）|
| `bsp.c` | USART 环形缓冲 + `printf` 重定向 + 毫秒时基 + DWT |
| `sched.c` | 统一调度器（周期 / 预算 / 超预算计数，`E` 命令打印）|
| `syscalls.c` | newlib 桩（消告警 + 给 malloc 提供 `_sbrk`）|
| `stm32f4xx_it.c` | 中断向量（`SysTick_Handler` → 心跳灯 + 时基）|

### 控制环

| 文件 | 作用 |
|---|---|
| `encoder.c` | TIM3/TIM4 四倍频，1456 counts/rev；多消费者增量分发（`ENC_C_*`）|
| `speed.c` | 速度环：PI + 前馈 + 抗积分饱和 + 目标斜坡 + **堵转保护**（400 ms）。参数运行时可改 `M F/I/R` |
| `track.c` | 巡线环：8 路灰度 → 位置 → PID → 差速；含黑匣子与扫参。限幅/斜率 `M L/S` 可改 |
| `turn.c` | 定角转弯（陀螺 + 编码器预测）。参数 **可在线改**：`M C`(CPS 1200) / `M T`(容差 2.0°) / `M O`(超时 6000) / `M P`(预测 0.15) |
| `imu.c` | BMI270（100 Hz；⚠️ `gyr.bwp` 未设 —— 见 `../交接/约束台账.md`）|
| `tof.c` | VL53L1X（轮询，50 ms 预算 / 100 ms 周期）|
| `odom.c` | **P1 里程积分**：吃 `ENC_C_ODOM` 增量、算左右轮 mm（`O M` / `O P` / 遥测 `DIST=`）|

### 行为与交互

| 文件 | 作用 |
|---|---|
| `auto.c` | 自动避障（按编码器里程转向）|
| `blackbox.c` | 黑匣子（100 Hz 记录，`O D` 倾倒，**17 列**）|
| `hmi.c` | TFT ST7789 + WS2812B（`PB2` 必须直写 `BSRR`）|
| `heartbeat.c` | PC13 心跳灯（**在 SysTick 中断里**，主循环卡住也能看出中断活着）|
| `esp8266.c` | ESP8266 AT 驱动（3 s 预算 + 环形缓冲，**不再阻塞控制环**）|
| `wifi_config.h` | ⚠️ **换环境改这一个文件**（但**是 5 个值**，不是 1 个 —— 见该文件头部清单）。`CMD_DUTY_MAX` 在 **`:96`** |

> 📌 **行数故意不写在这张表里** —— 每改一次代码就漂一次（2026-10-04 一核对，原来 18 个数字全过期，还漏了新模块）。
> 想知道某个文件多大，直接看文件。

> 💡 **加外设时**：从 `.eide/eide.yml` 的 `excludeList` 里把对应的 `stm32f4xx_hal_xxx.c` 删掉。
> （2026-10-04 起只有**一套**源文件清单了 —— `build.ps1` 那份已随脚本删除。）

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
| [10 月固件导览](../归档/2026-10/2026-10-05-固件说明.md) | v0.4 的代码结构和实现背景 |
| `CHANGELOG.md` | ⚫ **只记到 v0.4**；此后版本历史以 `git log --oneline` 为准 |

> 早期备赛路线图见 `../归档/2026-09/`。
