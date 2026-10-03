# UART 通讯协议 · STM32F411（USART1）↔ OpenMV（CloseMV/H743）


> **状态**：⚫ 冻结 · 备用方案，**未采用**；OpenMV 是另一个独立项目 · 最后核对 **2026-10-04**
> （项目目录规范见根目录 `README.md` §六）

> 场景：**自动避障时插 OpenMV，遥控时插 JDY-31**，两者共用 `U8` 座（PA9/PA10），
> 用 2×2 跳线块二选一，**不共存、不同时驱动**。
>
> 串口参数：**115200 8N1**（与 JDY-31 一致，跳线切换时不用改配置）

---

## 一、为什么要自定义协议，不能直接传字符串

因为 `USART1` **同一个中断里以前收的是遥控指令**。如果 OpenMV 乱发字节，
STM32 会把它当成遥控命令解析 → 状态机跑飞。

所以三条纪律：

1. **OpenMV 只应答，绝不主动发**（STM32 问一次，它答一次）
2. **每帧必须有帧头 + 长度 + 校验**，解析失败直接丢弃
3. **超时机制**：300 ms 没应答 = 认为相机不在，走降级策略

---

## 二、帧格式

```
偏移  长度  字段      说明
 0     1    SYNC      固定 0xA5
 1     1    LEN       数据长度（不含帧头/长度/校验），本协议取 4
 2     1    CMD       命令码
 3    LEN   DATA      载荷
3+LEN  1    CHK       CRC-8（多项式 0x07，覆盖 SYNC..DATA 全部字节）
```

固定 8 字节一帧 → 115200 下约 **0.7 ms** 传完，延迟可忽略。

### 命令码

| CMD | 方向 | 含义 | DATA |
|---|---|---|---|
| `0x01` | STM32 → OpenMV | 查询障碍物方位 | 无（LEN=0） |
| `0x81` | OpenMV → STM32 | 应答 | `[left, center, right, conf]` |
| `0x02` | STM32 → OpenMV | 心跳/探活 | 无 |

### 应答数据定义

| 字节 | 含义 | 取值 |
|---|---|---|
| `left` | 左侧空旷度 | 0–255，**越大越空** |
| `center` | 正前方空旷度 | 同上 |
| `right` | 右侧空旷度 | 同上 |
| `conf` | 置信度 | 0–100；**< 40 视为不可信，STM32 忽略本帧** |

> **空旷度而非距离**：STM32 侧的决策逻辑是"哪边空往哪边走"，
> 直接给空旷度可以省掉单位换算，也避免两边对"米/毫米"理解不一致。

---

## 三、时序

```
STM32                                  OpenMV
  │                                      │
  │──── 0xA5 00 01 CRC ─────────────────>│  查询（5 字节）
  │                                      │  取帧 / 跑算法 / 算空旷度
  │<──── 0xA5 04 81 L C R conf CRC ──────│  应答（8 字节）
  │                                      │
  │  超时 300 ms 无应答 → 降级            │
```

**轮询周期建议 50–100 ms**（和 VL53L1X 的 50 ms 周期对齐，别更密，
相机单帧处理 30–80 ms 是物理下限，问太快只会拿到旧数据）。

---

## 四、STM32 侧（C 骨架）

> 注意：本板 `USART1` 中断**同时服务蓝牙和 OpenMV**，所以解析器要写成通用的。

```c
/* ---------- 协议常量 ---------- */
#define FRAME_SYNC      0xA5
#define CMD_QUERY       0x01
#define CMD_ACK         0x81

#define CAM_TIMEOUT_MS  300
#define CAM_CONF_MIN    40

/* ---------- CRC-8 (poly 0x07) ---------- */
static uint8_t crc8(const uint8_t *p, uint16_t n)
{
    uint8_t c = 0;
    while (n--) {
        c ^= *p++;
        for (uint8_t i = 0; i < 8; i++)
            c = (c & 0x80) ? (uint8_t)((c << 1) ^ 0x07) : (uint8_t)(c << 1);
    }
    return c;
}

/* ---------- 接收状态机 ---------- */
typedef enum { S_SYNC, S_LEN, S_CMD, S_DATA, S_CHK } rx_state_t;

static volatile rx_state_t s_state = S_SYNC;
static volatile uint8_t    s_len, s_cmd, s_idx;
static volatile uint8_t    s_data[16];
static volatile uint8_t    s_buf[19];      /* SYNC+LEN+CMD+DATA+CHK 的最大长度 */
static volatile uint8_t    s_bufn;

/* 相机数据（由解析器填充） */
static volatile uint8_t cam_left, cam_center, cam_right, cam_conf;
static volatile uint32_t cam_last_ms;      /* 最近一次有效应答的时间戳 */
static volatile uint8_t  cam_valid;

/* 在 USART1 的 RXNE 中断里逐字节喂进来 */
void cam_rx_byte(uint8_t b)
{
    switch (s_state) {
    case S_SYNC:
        if (b == FRAME_SYNC) { s_buf[0] = b; s_bufn = 1; s_state = S_LEN; }
        break;

    case S_LEN:
        if (b > sizeof(s_data)) { s_state = S_SYNC; break; }   /* 非法长度，重同步 */
        s_len = b; s_buf[s_bufn++] = b; s_state = S_CMD;
        break;

    case S_CMD:
        s_cmd = b; s_buf[s_bufn++] = b; s_idx = 0;
        s_state = (s_len == 0) ? S_CHK : S_DATA;
        break;

    case S_DATA:
        s_data[s_idx] = b; s_buf[s_bufn++] = b;
        if (++s_idx >= s_len) s_state = S_CHK;
        break;

    case S_CHK:
        s_buf[s_bufn] = b;
        if (crc8((const uint8_t *)s_buf, s_bufn) == b) {       /* 校验通过 */
            if (s_cmd == CMD_ACK && s_len == 4) {
                cam_left   = s_data[0];
                cam_center = s_data[1];
                cam_right  = s_data[2];
                cam_conf   = s_data[3];
                cam_last_ms = HAL_GetTick();
                cam_valid  = (cam_conf >= CAM_CONF_MIN) ? 1 : 0;
            }
        }
        s_state = S_SYNC;                                       /* 无论对错都重同步 */
        break;
    }
}

/* ---------- 发起一次查询 ---------- */
void cam_query(void)
{
    uint8_t f[5];
    f[0] = FRAME_SYNC; f[1] = 0x00; f[2] = CMD_QUERY;
    f[3] = crc8(f, 3);
    HAL_UART_Transmit(&huart1, f, 4, 10);
}

/* ---------- 超时判定 ---------- */
uint8_t cam_online(void)
{
    return (HAL_GetTick() - cam_last_ms) < CAM_TIMEOUT_MS;
}
```

### 🔴 开机自检（强烈建议加）

跳线插错、相机没上电、程序没跑——这三种情况车都会**盲跑**。
上电时先探活，失败就**拒绝启动电机 + 蜂鸣器报警**：

```c
/* 返回 1 = 相机在线，0 = 不在 */
uint8_t cam_selfcheck(void)
{
    cam_last_ms = 0;
    for (int i = 0; i < 10; i++) {          /* 1 秒内试 10 次 */
        cam_query();
        HAL_Delay(100);
        if (cam_online()) return 1;
    }
    return 0;
}

void app_init(void)
{
    if (!cam_selfcheck()) {
        /* 相机不在：要么跳线在蓝牙档，要么相机没跑起来 */
        buzzer_beep(3);
        /* 自动模式下直接锁死，避免盲跑 */
        motor_lock();
        lcd_show("CAM NOT FOUND - CHECK JUMPER");
        while (1) { }
    }
}
```

### 决策用法

```c
if (cam_online() && cam_valid) {
    if (cam_left  > cam_center && cam_left  > cam_right)        turn_left();
    else if (cam_right > cam_center && cam_right > cam_left)    turn_right();
    else                                                        go_straight();
} else {
    /* 降级：回到 VL53L1X 的 ROI 电子左右扫，或"固定往左绕" */
    fallback_to_tof();
}
```

> **降级路径必须有**。相机在赛道上被震松、线接触不良、强光干扰——
> 任何一种都会让 `conf` 掉下去。有降级就还能跑完，没有就是 0 分。

---

## 五、OpenMV 侧（MicroPython）

```python
# CloseMV / H743 + OV5640 —— 视觉从机
# 只应答 STM32 的查询，绝不主动发送
import sensor, time
from machine import UART, LED

SYNC = 0xA5
CMD_QUERY = 0x01
CMD_ACK   = 0x81

uart = UART(3, 115200)          # ← 具体 id 和引脚以上机实测为准（见 查UART引脚.py）

def crc8(data):
    c = 0
    for b in data:
        c ^= b
        for _ in range(8):
            c = ((c << 1) ^ 0x07) & 0xFF if (c & 0x80) else (c << 1) & 0xFF
    return c

def send_ack(left, center, right, conf):
    body = bytes([SYNC, 4, CMD_ACK, left, center, right, conf])
    uart.write(body + bytes([crc8(body)]))

sensor.reset()
sensor.set_pixformat(sensor.RGB565)
sensor.set_framesize(sensor.QVGA)
sensor.skip_frames(time=1000)

led = LED("LED_BLUE")
led.on()                        # 常亮 = 相机就绪

while True:
    if uart.any():
        b = uart.read(1)
        if b and b[0] == SYNC:
            rest = uart.read(3)          # LEN, CMD, CHK
            if rest and len(rest) == 3 and rest[1] == CMD_QUERY:
                if crc8(bytes([SYNC, rest[0], rest[1]])) == rest[2]:

                    # ===== 这里换成你的避障算法 =====
                    img = sensor.snapshot()
                    # 示例：把画面分三块，统计非背景像素占比作为"空旷度"
                    w = img.width()
                    third = w // 3
                    area = img.height() * third
                    def openness(x0):
                        blobs = img.find_blobs([(0, 60, -20, 30, -20, 30)],
                                               roi=(x0, 0, third, img.height()),
                                               pixels_threshold=area // 20)
                        occ = sum(b.pixels() for b in blobs)
                        return max(0, min(255, 255 - int(occ * 255 / area)))
                    L = openness(0)
                    C = openness(third)
                    R = openness(third * 2)
                    conf = 100
                    # ===== 算法结束 =====

                    send_ack(L, C, R, conf)
    time.sleep_ms(2)
```

---

## 六、上线前必做清单

| # | 检查项 | 怎么验 |
|---|---|---|
| 1 | 跳线帽**成对**在 OpenMV 档 | 目视 + 万用表量 PA9↔OpenMV RX 通断 |
| 2 | **共地**已接 | 万用表量两板 GND 之间 < 1 Ω |
| 3 | 两边波特率都是 115200 | 抓一帧看 |
| 4 | OpenMV 开机蓝灯常亮 | 目视 |
| 5 | STM32 自检能过 | 上电不复位报警 |
| 6 | **拔掉相机后**，STM32 能正确进入降级 | 人为拔线测一次 |
| 7 | 切回蓝牙档，遥控正常 | 遥控器实测 |

> 第 6 条最容易漏，但在赛场上恰恰最要命。
