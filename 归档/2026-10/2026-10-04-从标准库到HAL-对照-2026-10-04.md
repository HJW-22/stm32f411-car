# 从标准库到 HAL —— 按你已有的代码对照


> **状态**：🟡 参考 · **读者**：都 · 最后核对 **2026-10-04**
> 学习对照：标准库写法 ↔ 本工程 HAL 写法（**不是固件维护文档**，是给自己看的）
> （项目目录规范见根目录 `README.md` §六）

> 这份是**给你自己看的**。左边是你已经在 `stm32_jx\stm32_car_old\stm32_car\Hardware\` 里写过的代码，
> 右边是这个工程里对应的 HAL 写法。
>
> **结论先放这儿：你写过的每一个外设，HAL 里都能一一对上，没有一个是"新概念"。**

---

## 0. 先认清一件事：变的是名字，不是原理

| 你已经会的（F103 标准库） | 这个工程（F411 HAL） | 真实差距 |
|---|---|---|
| `RCC_APB1PeriphClockCmd(RCC_APB1Periph_TIM2, ENABLE)` | `__HAL_RCC_TIM2_CLK_ENABLE()` | **就是换了个宏** |
| `GPIO_InitStructure.GPIO_Mode = GPIO_Mode_AF_PP` | `GPIO_InitStruct.Mode = GPIO_MODE_AF_PP` | 名字几乎一样 |
| `TIM_TimeBaseInitStructure.TIM_Period = ARR` | `htim.Init.Period = ARR` | **一样** |
| `TIM_OCInitStructure.TIM_Pulse = CCR` | `oc.Pulse = CCR` | **一样** |
| `TIM_OC1Init(TIM2, &s)` | `HAL_TIM_PWM_ConfigChannel(&htim2, &oc, TIM_CHANNEL_1)` | 合并成一次调用 |
| `TIM_SetCompare1(TIM2, val)` | `__HAL_TIM_SET_COMPARE(&htim2, TIM_CHANNEL_1, val)` | **一样** |
| `TIM_Cmd(TIM2, ENABLE)` | `HAL_TIM_PWM_Start(&htim2, TIM_CHANNEL_1)` | 一样 |

**`PWM.c` 里你自己写的注释 `//PWM的频率 =72MHz/PSC/ARR`、`//PWM的占空比 =CCR/ARR` —— 这两条在 HAL 里一个字都不用改**，
只是 72 MHz 换成 **100 MHz**（见 §4）。

---

## 1. 你的 `PWM.c` → 本工程 `main.c` 的 `motor_pwm_init()`

**你写的（标准库）**
```c
RCC_APB1PeriphClockCmd(RCC_APB1Periph_TIM2, ENABLE);
RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOA, ENABLE);

GPIO_InitStructure.GPIO_Mode  = GPIO_Mode_AF_PP;
GPIO_InitStructure.GPIO_Pin   = GPIO_Pin_0 | GPIO_Pin_1;
GPIO_InitStructure.GPIO_Speed = GPIO_Speed_50MHz;
GPIO_Init(GPIOA, &GPIO_InitStructure);          // ← 注意：标准库这里不用指定复用功能

TIM_TimeBaseInitStructure.TIM_Period    = ARR;
TIM_TimeBaseInitStructure.TIM_Prescaler = PSC;
TIM_TimeBaseInit(TIM2, &TIM_TimeBaseInitStructure);

TIM_OCInitStructure.TIM_OCMode   = TIM_OCMode_PWM1;
TIM_OCInitStructure.TIM_Pulse    = 0;           // CCR
TIM_OC1Init(TIM2, &TIM_OCInitStructure);
TIM_OC1PreloadConfig(TIM2, TIM_OCPreload_Enable);
TIM_Cmd(TIM2, ENABLE);
```

**对应的 HAL（本工程 `src/main.c`）**
```c
__HAL_RCC_TIM2_CLK_ENABLE();                    // ← 替代 RCC_APB1PeriphClockCmd

GPIO_InitTypeDef g = {0};
g.Pin       = MOT_R_IN2_PIN | MOT_R_IN1_PIN | MOT_L_IN2_PIN | MOT_L_IN1_PIN;
g.Mode      = GPIO_MODE_AF_PP;                  // ← 一样
g.Pull      = GPIO_NOPULL;
g.Speed     = GPIO_SPEED_FREQ_VERY_HIGH;
g.Alternate = GPIO_AF1_TIM2;                    // ★★★ 这一行是 F4 才有的，见 §3
HAL_GPIO_Init(MOT_GPIO_PORT, &g);

htim2.Instance           = MOT_PWM_TIM;
htim2.Init.Prescaler     = 0;                   // ← 就是 PSC
htim2.Init.Period        = MOT_PWM_ARR;         // ← 就是 ARR（4999 → 20 kHz）
htim2.Init.CounterMode   = TIM_COUNTERMODE_UP;
htim2.Init.AutoReloadPreload = TIM_AUTORELOAD_PRELOAD_ENABLE;   // ← 就是 OCPreload
HAL_TIM_PWM_Init(&htim2);

TIM_OC_InitTypeDef oc = {0};
oc.OCMode     = TIM_OCMODE_PWM1;                // ← 一样
oc.Pulse      = 0;                              // ← 就是 CCR
oc.OCPolarity = TIM_OCPOLARITY_HIGH;
HAL_TIM_PWM_ConfigChannel(&htim2, &oc, TIM_CHANNEL_1);   // 四个通道各调一次
HAL_TIM_PWM_Start(&htim2, TIM_CHANNEL_1);                // ← 替代 TIM_Cmd
```

> **看出来了吗**：结构体的字段名几乎一一对应，只是标准库要分 3 次调用（TimeBase / OC / Cmd），
> HAL 合并成 2 次（Init / ConfigChannel+Start）。
> **你原来对 ARR/PSC/CCR 的理解 100% 直接可用。**

---

## 2. 你的 `Encoder.c` → HAL 编码器

**你写的（标准库）**
```c
TIM_TimeBaseInitStructure.TIM_Period    = 65536 - 1;
TIM_TimeBaseInitStructure.TIM_Prescaler = 1 - 1;
TIM_TimeBaseInit(TIM4, &TIM_TimeBaseInitStructure);

TIM_ICInitSrtucture.TIM_Channel  = TIM_Channel_1;
TIM_ICInitSrtucture.TIM_ICPolarity = TIM_ICPolarity_Rising;
TIM_ICInitSrtucture.TIM_ICSelection = TIM_ICSelection_DirectTI;
TIM_ICInitSrtucture.TIM_ICPrescaler = TIM_ICPSC_DIV1;
TIM_ICInitSrtucture.TIM_ICFilter   = 0x0;       // ← 滤波
TIM_ICInit(TIM4, &TIM_ICInitSrtucture);
TIM_EncoderInterfaceConfig(TIM4, TIM_EncoderMode_TI12, ...);
```

**对应的 HAL**
```c
TIM_Encoder_InitTypeDef s = {0};
s.EncoderMode  = TIM_ENCODERMODE_TI12;          // ← 一样（A/B 双边沿 = 4 倍频）
s.IC1Polarity  = TIM_ICPOLARITY_RISING;         // ← 一样
s.IC1Selection = TIM_ICSELECTION_DIRECTTI;      // ← 一样
s.IC1Prescaler = TIM_ICPSC_DIV1;                // ← 一样
s.IC1Filter    = 0x0F;                          // ← 一样（硬件手册 §8.4 建议拉满抗电机噪声）
/* IC2 同理 */
htim3.Init.Period = 65535;
HAL_TIM_Encoder_Init(&htim3, &s);
HAL_TIM_Encoder_Start(&htim3, TIM_CHANNEL_ALL);
```
读计数：`__HAL_TIM_GET_COUNTER(&htim3)` ← 替代 `TIM_GetCounter(TIM4)`

> **同样是一一对应。** 而且你在 F103 上已经踩过"16 位回绕"这个坑了 ——
> 硬件手册 §8.4 那个 `(int16_t)(now - last)` 的写法，你现在的代码里就是这么处理的。

---

## 3. ★ 唯一真正的新东西：引脚复用（AFR）

这是 F1 → F4 **唯一一个概念上真的变了**的地方，也是最容易卡住的。

| | F103（你熟的） | F411（本板） |
|---|---|---|
| 机制 | `GPIO_PinRemapConfig()` 改 **AFIO->MAPR**，只能整组重映射 | 每个引脚有独立的 **4-bit AF 编号**，写在 `GPIOx->AFR[]` |
| 在 HAL 里 | 不用写 | **`GPIO_InitStruct.Alternate = GPIO_AF7_USART1;`** |

**就这么一条。** 每个外设的 AF 编号是固定的（查数据手册表）：

| 外设 | AF 编号 | 本板用到 |
|---|---|---|
| TIM2 | `GPIO_AF1_TIM2` | PA0–PA3 电机 PWM |
| TIM3 / TIM4 | `GPIO_AF2_TIM3` / `GPIO_AF2_TIM4` | PB4–PB7 编码器 |
| I2C1 | `GPIO_AF4_I2C1` | PB8/PB9 |
| SPI2 | `GPIO_AF5_SPI2` | PB13/PB15 TFT |
| USART1 | `GPIO_AF7_USART1` | PA9/PA10 蓝牙 |
| USART6 | `GPIO_AF8_USART6` | PA11/PA12 WiFi |

> ⚠️ **忘了填 `Alternate` 会怎样**：引脚配成了复用推挽，但没说是哪个外设 → **引脚不输出，示波器上什么都没有**。
> 这是 F1 转 F4 最经典的坑，记住这一条就够了。

---

## 4. 主频 72 → 100 MHz：只有数字变了

| | F103 | F411 |
|---|---|---|
| 晶振 HSE | 8 MHz | **25 MHz** |
| 主频 | 72 MHz | **100 MHz** |
| APB1 | 36 MHz | 50 MHz（**定时器 ×2 = 100 MHz**）|
| Flash 等待 | 2 WS | **3 WS** |
| 你的 PWM 公式 | `72MHz / PSC / ARR` | **`100MHz / PSC / ARR`** |

**本工程**：`PSC=0, ARR=4999` → 100 MHz / 5000 = **20 kHz**（你原来 72 MHz 下的参数要重算，公式不变）

> Flash 等待周期和电压等级，HAL 的 `HAL_RCC_ClockConfig(&c, FLASH_LATENCY_3)` 已经处理了，
> **不用像标准库那样自己开 `FLASH_SetLatency()`**。

---

## 5. 你其它的驱动，全都用得上

| 你的文件 | 行数 | 这个工程里怎么办 |
|---|---:|---|
| `PID_Positional.c/h` | **182 + 81** | ⭐ **原样搬过来就能用** —— PID 是纯数学，跟芯片一点关系都没有 |
| `Serial.c` | 488 | 换成 `HAL_UART_Receive_IT()` / `HAL_UARTEx_ReceiveToIdle_DMA()`，**环形缓冲的思路完全一样** |
| `_I2C.c` | 444 | 换成 `HAL_I2C_Mem_Read/Write()`（你是软件 I2C 还是硬件 I2C？两种 HAL 都支持）|
| `MPU6050.c` | 404 | ⭐ **最有价值的一份** —— 你会写 IMU 驱动，**BMI270 只是换本寄存器手册**，初始化流程（唤醒→配置→读数据）一模一样 |
| `esp8266.c` + `_uart.c` | **635** | ⭐ 你做过 TCP 收发，**这块直接复用思路**，只是接的 UART 从 USART2 换成 USART6 |
| `OLED.c` + `Font.c` | **1222** | 换 ST7789 彩屏，**SPI + DC/CS/RES 的控制方式你已经会了**，只是数据量从 1 KB 变 150 KB（手册 §8.5 建议上 DMA）|
| `Motor.c` | 53 | ⭐ 你的 `SetSpeed()` 方向逻辑 **直接搬** —— 本工程 `motor_set()` 就是同一个东西 |
| `EEPROM.c` / `IWDG.c` / `Timer.c` / `Delay.c` | 137 | F411 没有片内 EEPROM（用 Flash 模拟）；IWDG/Timer/Delay 同理换 HAL API |

---

## 6. 一句话总结

> **你担心的"跟不上"，实际工作量分布是这样的：**
>
> | 内容 | 占比 | 难度 |
> |---|---:|---|
> | 你已经会、只需换 API 名字 | **~70%** | ⭐ 照抄 |
> | 唯一的新概念（AFR 复用编号） | **~5%** | ⭐⭐ 记住"要填 Alternate"就行 |
> | 真正的新模块（BMI270 / VL53L1X / ST7789 / WS2812B） | **~25%** | ⭐⭐⭐ 但都是"找个驱动库接进来" |
>
> **难点不在 F1→F4，也不在标准库→HAL。**
> 难点在"你第一次同时把 6 个外设塞进一块自己画的板子里" —— 这是**工程复杂度**的难，不是**技术门槛**的难。
> 而工程复杂度，恰恰是最适合"一个模块一个模块来"的。

---

## 7. 建议的推进顺序（每一步都能单独验证）

| 步 | 做什么 | 为什么排这个顺序 |
|---:|---|---|
| **1** | 烧现在的 v0.1，看串口有没有启动打印 | 先证明**工具链 + 烧录 + 串口**这条链路是通的。这一步过了，后面所有问题都能靠 printf 定位 |
| **2** | 改 `motor_set()` 让一个轮子转起来 | 你 100% 会的东西。**先建立信心** |
| **3** | 加 TIM3/TIM4 编码器，串口打印 counts | 你写过 `Encoder.c`，**照搬思路**。顺便验证 §8.4 说的"正 PWM 时 counts 递增" |
| **4** | 把 `PID_Positional.c` 搬进来，跑单轮速度环 | ⭐ 你最熟的部分。**到这一步，你已经有一个能跑的车了** |
| **5** | 加循迹（PA4–PA7，4 IO 读 8 通道） | 纯 GPIO + ADC，简单 |
| **6** | 加 I²C 传感器（先 VL53L1X，再 BMI270） | 你写过 MPU6050，**流程一样** |
| **7** | 加 TFT / WS2812B / 蓝牙调参 | 锦上添花，随时可以砍 |

> **每做完一步就烧一次、看一眼串口**。不要一次写 500 行再烧 —— 那是卡死的唯一原因。

---

# 附：别忘了你做过 FOC

> 写这份对照表的时候我只看了 `stm32_jx`（F103 标准库那个车）。
> 后来看了 `dengfoc\test_dengfoc` 的 git 记录：

```
2025-09-18  first commit
2025-09-19  开环 foc 速度算法
2025-09-21  闭环 foc 位置算法(串口设置目标值)
2025-09-23  闭环 foc 速度算法
2025-09-24  删除了冗余的代码, MyFOC 加入的注释
2025-10-10  开环 foc 力矩算法(速度)
```

跟着 DengFOC 的课程（`dengfoc\v4\v4\` 里有"ESP有感 FOC 历程资料""ESP无感 FOC 历程资料"），
**代码是自己敲的**：`MyFOC.cpp`(271行) / `MyPID` / `MyWIFI` / `MyInlineCurrent`，
用到 AS5600 磁编码器、在线电流采样、低通滤波、Ud/Uq（Park 变换）、Ualpha/Ubeta（Clarke 变换），
用 PlatformIO + git 管理。

**那这个车项目对你来说是什么难度？**

| 本板要做的 | 你在 FOC 里接触过的 |
|---|---|
| 10 ms 速度环 | 20 kHz 电流环 —— 快 200 倍 |
| 2 路独立 PWM，死区由 A4950 内部处理 | 三相互补 PWM + 死区 + SVPWM |
| 慢速 ADC 读电池 | ADC 与 PWM 同步采样读相电流 |
| 正交编码器计数 | 磁编码器角度跟踪 + 电角度换算 |
| 单环速度 PID | 电流环 → 速度环 → 位置环 |

> **注意分寸**：FOC 是**跟着课程走的**，不是自己从零设计的。
> 但"能把闭环 FOC 调通"这件事本身，说明你已经跨过了这些坎：
> - ✅ 实时控制的时序概念（中断里该干什么、不该干什么）
> - ✅ PID 怎么调、积分饱和怎么处理
> - ✅ 传感器数据怎么进控制环
> - ✅ 用 git / PlatformIO 管理工程
>
> **这些是可以直接用的。** 车项目里没有比它们更难的东西 ——
> 唯一新的是**这块板子是你自己画的**（而板子已经用 0.02 mm 栅格验过：0 短路 / 0 断线 / 0 死铜）。
>
> 所以难度判断是：**够得着，但要一步一步来，不能跳。**

### 能直接搬过来的

| 你的 FOC / 车代码 | 小车项目里对应什么 |
|---|---|
| `stm32_car\Hardware\PID_Positional.c` (182行) | 车速度环 PID —— **换个被控量就能用** |
| `dengfoc\src\MyPID.cpp` | 同上，可对照着看两种写法 |
| `src\lowpass_filter.cpp/h` | 测速滤波 —— 一样 |
| `src\AS5600.cpp/h` | `stm32_car\Hardware\Encoder.c` + TIM3/TIM4 正交编码器 —— **思路一样** |
| `src\lnlineCurrent.cpp/h` | ADC 读 `BAT_ADC` / `ADC_KEY` —— 一样 |
| `src\MyWIFI.cpp/h` | 上位机调参（v1.0 先不做，用串口） |
| `stm32_car\Hardware\Motor.c` | ⭐ **`SetSpeed()` 的方向逻辑直接搬** |
| `stm32_car\Hardware\OLED.c` | 屏的驱动思路（本板是 SPI 彩屏，控制方式类似）|


