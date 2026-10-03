# 固件版本历史（CHANGELOG）


> **状态**：⚫ 冻结 · **读者**：都 · 最后核对 **2026-10-04**
> **只记到 v0.4**；此后版本历史以 `git log --oneline` 为准
> （项目目录规范见根目录 `README.md` §六）

> 从 v0.4 起，**版本历史以 git 为准**（`git log --oneline`），本文件只记"每个版本做了什么"。
> 代码注释里只保留**踩过的坑**与**为什么这么写**，不再堆版本流水账。

## v0.4 · 2026-10-02
**主题：HMI 三件套 + 网页控制台 + 几个实测驱动的修正**

新增
- `src/hmi.c/h`：HMI 三件套
  - ST7789 TFT（SPI2 @12.5 MHz，初始化序列照抄厂家参考代码，开机画 8 条彩条）
  - WS2812B（PB2，DWT 周期计数器做 ns 级时序）
  - 四键 ADC 梯田（PB0，3 次采样中值 + 50 ms **事件打印**）
- 命令：`K` 读按键 · `C r g b` 设灯色 · `S` TFT 测试 · `F <kHz>` 运行时改 PWM 频率 ·
  `B <ms>` 蜂鸣器 · `W 0/1` WS 数据线静态电平诊断
- `tools/pc_web.py` + `tools/web/index.html`：网页控制台（纯标准库桥接 + 单页前端）

修复
- 🔴 **WS2812B 永远不变色（默认白）**：位操作里用了 `HAL_GPIO_WritePin()`，
  每次 ~25 周期把 `T0H` 拉到 ~0.60 µs、`T1H` 拉到 ~1.00 µs（超出灯珠容差）
  → 改为**直写 `BSRR`**；发送期间 `__disable_irq()`；复位时间 60 µs → 300 µs（兼容 SK6812）
- 按键 1 Hz 遥测漏掉快按 → 改成 50 ms 轮询 + 键值变化才打印
- 清掉 4 条编译警告（`-Wmisleading-indentation` ×3、`-Wunused-function` ×1）

变更
- `MOT_R_INVERT = 1`（实测右轮正 PWM 是后退）
- 电机驱动改为**互补驱动（locked-antiphase）**，修掉单极性时的大死区（0.55~0.75 → 0.35~0.40）
- PWM 频率改为运行时可调（`s_pwm_arr`），上限 30 kHz（A4950 的 `I_BB` 规格约束）

## v0.3 · 2026-10-01
- 🔴 **删除 `key_check.c/h` 整套按键守卫**：用户已把 WeAct 板的 KEY 按键**物理拆除**
  （守卫会在电机噪声下误判"按键被压住"，导致轮子不转只在响）。PA0 从此是干净的右电机 IN2
- `MOT_R_INVERT` 相关注释更新；主循环加入编码器遥测

## v0.2 · 2026-10-01
- WiFi TCP 调试通道：ATK-MW8266D 透传（AT+CIPMODE=1 + CIPSEND）+ 文本命令 `L/R/X/T/?`
- `printf` 自动换路：未联网走 USART1，联网后走 USART6 → TCP

## v0.1 · 2026-09-30
- 100 MHz 时钟（HSE 25 MHz）/ USART1 `printf` / PC13 心跳灯 / 电池电压 ADC
