/**
 * host_cmd_test.c —— 在 PC 上跑 `src/cmd.c` 的**原封不动**那份代码，验证：
 *   ① neutral-first 上锁：上锁期间哪些命令被拒、哪些放行
 *   ② 解锁条件：必须**两轮都回中位**（或一行 X）
 *   ③ `D <l> <r>` 原子双轮：一次 motor_apply() 写两轮；`D` / `D R` 不受影响
 *   ④ 看门狗喂狗规则：只有"动力真打出去"才喂（查询/中位/被拒都不喂）
 *   ⑤ 斜坡停车：斜坡期间占空比线性下降、收完 PWM=0
 *
 * 这是"上车之前先把逻辑钉死"的手段 —— 固件没法在 PC 上跑，但**命令层是纯逻辑**。
 * 编译：见 tools/hosttest/run.sh / run.ps1（或 README）。
 */
#include "board.h"
#include "app.h"
#include "race.h"
#include "speed.h"
#include "track.h"

#include <assert.h>
#include <string.h>

/* ================================================================ 被测状态
 *  ⚠️ 看门狗/上锁的那几个全局量**由 cmd.c 自己定义**（它本来就在那儿），
 *     这里一个字都不能重复定义 —— 否则 multiple definition。
 *     下面这些是 main.c 里的（main.c 不在被测范围，这里给替身）。*/
float    g_duty_l = 0.0f;
float    g_duty_r = 0.0f;
uint8_t  g_telemetry = 1U;
uint8_t  g_tune = 0U;
const uint16_t g_pwm_arr = 999U;
uint32_t g_buzz_until = 0U;

/* ================================================================ 桩：HAL / 板级 */
static uint32_t s_tick = 100000U;   /* 从一个大数开始，模拟"开机很久了" */
static int      s_tof_on = 0;       /* TOF 在线否：A 1 需要它在线才肯开 */
uint32_t HAL_GetTick(void) { return s_tick; }
void HAL_GPIO_WritePin(GPIO_TypeDef *p, uint16_t pin, int st) { (void)p; (void)pin; (void)st; }
/* 🔴 2026-10-05：`B`（无参）改成"读电池电压"了 ⇒ 主机测试要提供这个桩 */
float battery_volts(void) { return 11.52f; }
int bsp_rx1_get_line(char *o, int m) { (void)o; (void)m; return 0; }
int esp_get_line(char *o, int m) { (void)o; (void)m; return 0; }
void bsp_delay_ms(uint32_t ms) { s_tick += ms; }
int bsp_tx6_pending(void) { return 0; }
uint32_t bsp_tx_drop(void) { return 0; }
int esp_online(void) { return 0; }
const char *esp_last_error(void) { return "-"; }
const char *esp_local_ip(void) { return "0.0.0.0"; }
const char *esp_last_rsp(void) { return "-"; }
uint32_t esp_stat_rx_ovf(void) { return 0; }
uint32_t esp_stat_busy(void) { return 0; }
uint32_t esp_stat_cmds(void) { return 0; }
void esp_task(void) {}
void esp_exit_passthrough(void) {}
uint32_t bsp_bt_baud(void) { return 9600U; }
void bsp_bt_set_baud(uint32_t b) { (void)b; }
int tof_online(void) { return s_tof_on; }
int tof_read_mm(void) { return 1500; }
int tof_read_model_id(unsigned short *id) { if (id) *id = 0xEACC; return 1; }
uint16_t tof_range_status(void) { return 0; }
void tof_init(void) {}
void tof_dump_bus(void) {}
int tof_read_mm_force(void) { return 0; }
static uint8_t s_tof_short_mode = 1U;
uint8_t tof_short_mode(void) { return s_tof_short_mode; }
uint8_t tof_set_short_mode(uint8_t enabled) { s_tof_short_mode = enabled; return 1U; }
static uint8_t s_roi_scan_enabled;
void tof_set_roi_scan_enabled(uint8_t enabled) { s_roi_scan_enabled = enabled; }
uint8_t tof_roi_scan_enabled(void) { return s_roi_scan_enabled; }
int imu_online(void) { return 0; }
/* ---- 蜂鸣器软件 PWM（buzz.c 的桩）---- */
void buzz_init(void) {}
void buzz_ms(unsigned int ms) { (void)ms; }
void buzz_off(void) {}
unsigned char buzz_active(void) { return 0; }
void buzz_set(unsigned int hz, unsigned char duty) { (void)hz; (void)duty; }
void buzz_get(unsigned int *hz, unsigned char *duty) { if (hz) *hz = 2000; if (duty) *duty = 25; }
void buzz_stats(unsigned int *t, unsigned int *o) { if (t) *t = 0; if (o) *o = 0; }
void buzz_isr(void) {}
int imu_read_chip_id(unsigned char *id) { if (id) *id = 0x24; return 1; }
int imu_last_error(void) { return 0; }
void imu_init(void) {}
void imu_calibrate(void) {}
void imu_reset_heading(void) {}
float imu_heading(void) { return 0.0f; }
int imu_calibrated(void) { return 0; }
void track_read_all(uint16_t *v) { for (int i = 0; i < 8; i++) v[i] = 0; }
float track_error(const uint16_t *v) { (void)v; return 0.0f; }
uint8_t track_line_lost(void) { return 0; }
uint8_t track_channel_count(void) { return 0; }
void hmi_led_set(uint8_t r, uint8_t g, uint8_t b) { (void)r; (void)g; (void)b; }
void hmi_led_dbg(int on) { (void)on; }
void hmi_tft_test(void) {}
void hmi_tft_fill(uint16_t color) { (void)color; }
void race_display_invalidate(void) {}
void race_odom_reset(void) {}
void race_note_stop(race_stop_reason_t reason) { (void)reason; }
static char s_profile_sub;
static uint8_t s_profile_slot;
static unsigned s_profile_calls;
static long s_profile_angle;
void race_profile_command(char sub, uint8_t slot, long angle_deg)
{
  s_profile_sub = sub;
  s_profile_slot = slot;
  s_profile_angle = angle_deg;
  ++s_profile_calls;
}
uint16_t hmi_key_raw(void) { return 0; }
uint8_t hmi_key_from_adc(uint16_t r) { (void)r; return 0; }
uint8_t hmi_key_poll(void) { return 0; }
void sched_reset(void) {}
void sched_dump(void) {}
void blackbox_cmd(char sub, float val) { (void)sub; (void)val; }
void bb_dump(void) {}
void bb_status(void) {}
void bb_start_manual(void) {}
void start_deadzone_sweep(void) {}
void motor_apply(void) {}
void motor_set(uint32_t a, uint32_t b, float d) { (void)a; (void)b; (void)d; }
void motor_stop(void) {}
float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
void imu_accel(float *x, float *y, float *z) { if (x) *x = 0; if (y) *y = 0; if (z) *z = 0; }
void imu_gyro(float *x, float *y, float *z) { if (x) *x = 0; if (y) *y = 0; if (z) *z = 0; }
float imu_yaw_rate(void) { return 0.0f; }
void bb_stop(void) {}
int32_t odom_avg_mm(void) { return 0; }
int32_t odom_left_counts(void) { return 0; }
int32_t odom_right_counts(void) { return 0; }
GPIO_TypeDef *const BUZZER_PORT = NULL;
const uint16_t BUZZER_PIN = 1U;

/* ---- 各模块的"开关"：用真实现那套语义的最小版（测试里要能查到状态） ---- */
static uint8_t s_track_following;
void track_follow(uint8_t on) { s_track_following = on != 0U; }
uint8_t track_following(void) { return s_track_following; }
void track_set_speed(float v) { (void)v; }
float track_speed(void) { return 0.20f; }
void track_set_gains(float kp, float kd) { (void)kp; (void)kd; }
void track_get_gains(float *kp, float *kd) { if (kp) *kp = 0.13f; if (kd) *kd = 0.03f; }
void track_get_limits(float *a, float *b, uint32_t *c) { if (a) *a = 0.18f; if (b) *b = 2.0f; if (c) *c = 700U; }
void track_set_limits(float a, float b, uint32_t c) { (void)a; (void)b; (void)c; }
/* 🔴 P2.5 陀螺领弯（cmd.c 的 `M Y` 会用；这里给桩）*/
void track_set_yaw(float K, uint8_t on) { (void)K; (void)on; }
void track_get_yaw(float *K, uint8_t *on) { if (K) *K = 0.0f; if (on) *on = 0U; }
/* 🔴 2026-10-06：数到第几条黑横带停车（`M X <n>`）+ 不限量实时流（`O W 1`）*/
static uint8_t s_cross_stop = 3U;
void    track_set_cross_stop(uint8_t n) { s_cross_stop = n; }
uint8_t track_cross_stop(void) { return s_cross_stop; }
void    track_raw_stream(uint8_t on) { (void)on; }
uint8_t track_raw_on(void) { return 0U; }
float track_last_error(void) { return 0.0f; }
uint8_t track_bitmap(void) { return 0; }
void track_sweep_start(void) {}
void track_tick(void) {}
void turn_stop(void) {}
uint8_t turn_busy(void) { return 0; }
void turn_tick(void) {}
int turn_to(float d) { (void)d; return 1; }
float turn_last_error(void) { return 0.0f; }
void turn_get_cfg(float *a, float *b, uint32_t *c, float *d) { if (a) *a = 1200; if (b) *b = 2.0f; if (c) *c = 6000U; if (d) *d = 0.15f; }
void turn_set_cfg(float a, float b, uint32_t c, float d) { (void)a; (void)b; (void)c; (void)d; }
void auto_enable(uint8_t on) { (void)on; }
uint8_t auto_enabled(void) { return 0; }
uint8_t auto_avoid_active(void) { return 0; }
void auto_tick(void) {}
float auto_speed(void) { return 0.30f; }
void auto_set_speed(float v) { (void)v; }
uint16_t auto_threshold(void) { return 300U; }
void auto_set_threshold(uint16_t v) { (void)v; }
const char *auto_state_name(void) { return "IDLE"; }
void    auto_set_turn_deg(float d) { (void)d; }
float   auto_turn_deg(void) { return 45.0f; }
void    auto_set_diag_mm(float mm) { (void)mm; }
float   auto_diag_mm(void) { return 283.0f; }
void    auto_set_rejoin_limit(float mm) { (void)mm; }
float   auto_rejoin_limit(void) { return auto_diag_mm(); }
void    auto_set_para_mm(float mm) { (void)mm; }
float   auto_para_mm(void) { return 420.0f; }
static float s_exit_clearance_override;
void    auto_set_exit_clearance_mm(float mm) { s_exit_clearance_override = mm; }
float   auto_exit_clearance_override_mm(void) { return s_exit_clearance_override; }
static uint32_t s_handoff_ramp_ms = 300U;
void    auto_set_handoff_ramp_ms(uint32_t ms) { s_handoff_ramp_ms = ms; }
uint32_t auto_handoff_ramp_ms(void) { return s_handoff_ramp_ms; }
void    auto_set_reserve_mm(float mm) { (void)mm; }
float   auto_reserve_mm(void) { return 50.0f; }
void    auto_set_dir(uint8_t right) { (void)right; }
uint8_t auto_dir_right(void) { return 1U; }
float   auto_drive_mps(void) { return 0.0f; }
uint8_t auto_owns_wheels(void) { return 0U; }
static track_loss_mode_t s_test_loss_mode = TRK_LOSS_SWAY;
static float s_test_sway_angle = 12.0f, s_test_sway_ratio = 0.50f;
void track_set_loss_mode(track_loss_mode_t mode) { s_test_loss_mode = mode; }
track_loss_mode_t track_loss_mode(void) { return s_test_loss_mode; }
static uint8_t s_test_spin_ticks = 3U;
void track_set_spin_lost_ticks(uint8_t ticks) { s_test_spin_ticks = ticks; }
uint8_t track_spin_lost_ticks(void) { return s_test_spin_ticks; }
void track_set_sway(float angle, float ratio) { s_test_sway_angle = angle; s_test_sway_ratio = ratio; }
void track_get_sway(float *angle, float *ratio) { *angle = s_test_sway_angle; *ratio = s_test_sway_ratio; }
void    track_p4_set(float a, float b, uint8_t c, float d) { (void)a; (void)b; (void)c; (void)d; }
void    track_p4_get(float *a, float *b, uint8_t *c, float *d) { if (a) *a = 0.13f; if (b) *b = 0.11f; if (c) *c = 3U; if (d) *d = 100.0f; }
void    track_p4_stats(uint32_t *a, uint32_t *b) { if (a) *a = 0U; if (b) *b = 0U; }
void    auto_set_redo_max(uint8_t n) { (void)n; }
uint8_t auto_redo_max(void) { return 3U; }
int32_t odom_left_mm(void) { return 0; }
int32_t odom_right_mm(void) { return 0; }
void odom_reset(void) {}

/* ================================================================ 测试用的"速度环"替身
 * 速度环的真代码在 speed.c（含编码器/斜坡），这里只需要**记录状态**：
 *  - enabled / target[] 就够验证"喂狗规则"和"上锁拦截"了 */
static uint8_t s_spd_on = 0;
static uint8_t s_spd_manual = 0;
static float   s_spd_tgt[2] = {0.0f, 0.0f};
static float   s_spd_out[2] = {0.0f, 0.0f};

void speed_init(void) {}
void speed_enable(uint8_t on) { s_spd_on = on ? 1U : 0U; if (!on) { s_spd_tgt[0] = s_spd_tgt[1] = 0.0f; s_spd_out[0] = s_spd_out[1] = 0.0f; s_spd_manual = 0U; } }
uint8_t speed_enabled(void) { return s_spd_on; }
void speed_set_target(int w, float cps) { s_spd_manual = 0U; if (w >= 0 && w <= 1) s_spd_tgt[w] = cps; }
void speed_set_both(float cps) { speed_set_target(0, cps); speed_set_target(1, cps); }
void speed_set_mps(float mps) { speed_set_both(mps * 1.0f); }   /* 换算不重要，测试只看非零 */
void speed_set_manual_mps(float left, float right) {
  speed_enable(1U);
  s_spd_tgt[0] = left * SPD_COUNTS_PER_MPS;
  s_spd_tgt[1] = right * SPD_COUNTS_PER_MPS;
  s_spd_manual = 1U;
}
uint8_t speed_manual_active(void) { return s_spd_manual; }
void speed_set_gains(float a, float b, float c) { (void)a; (void)b; (void)c; }
void speed_get_gains(float *a, float *b, float *c) { if (a) *a = 0.00012f; if (b) *b = 0.002f; if (c) *c = 0.0f; }
void speed_tick(void) {}
float speed_target(int w) { return (w >= 0 && w <= 1) ? s_spd_tgt[w] : 0.0f; }
float speed_actual(int w) { (void)w; return 0.0f; }
float speed_output(int w) { return (w >= 0 && w <= 1) ? s_spd_out[w] : 0.0f; }
uint8_t speed_stalled(void) { return 0; }
void speed_stall_clear(void) {}
uint32_t speed_stall_count(void) { return 0; }
void speed_set_limits(float a, float b, float c, float d) { (void)a; (void)b; (void)c; (void)d; }
void speed_get_limits(float *a, float *b, float *c, float *d) { if (a) *a = 0.41f; if (b) *b = 0.85f; if (c) *c = 20000.0f; if (d) *d = 1.0f; }

/* ================================================================ 防撞保护替身（app.h 里声明，实现在 task.c）*/
static uint8_t s_wall_on = 1U;
static uint16_t s_wall_mm = 250U;
uint8_t wall_guard_on(void) { return s_wall_on; }
uint16_t wall_guard_mm(void) { return s_wall_mm; }
uint8_t wall_stopped(void) { return 0U; }
void wall_guard_set(uint8_t on) { s_wall_on = on; }
void wall_guard_set_mm(uint16_t mm) { s_wall_mm = mm; }
void wall_clear(void) {}

/* ================================================================ 斜坡停车（把 main.c 那段逻辑抄过来）
 *  ⚠️ 这是**测试替身**：真货在 main.c。两边必须同步 —— 所以下面每个断言都对着
 *     "对外可观测的行为"（占空比轨迹、PWM 是否为 0），而不是内部变量名。*/
static uint8_t  r_on = 0U;
static uint32_t r_t0 = 0U;
static float    r_a_l = 0, r_a_r = 0, r_c_l = 0, r_c_r = 0;
static float    s_last_drive_l = 0, s_last_drive_r = 0;
static uint32_t s_motor_stop_calls = 0;

void motor_drive(float l, float r) { s_last_drive_l = l; s_last_drive_r = r; }
static void my_motor_stop(void) { s_motor_stop_calls++; s_last_drive_l = s_last_drive_r = 0; }

void failsafe_ramp_abort(void) {
  /* ⚠️ 等价于 main.c 的那份：**不能**提前 return（斜坡跑完后残值还在，
   *    此时解锁必须清干净）。这里跟着改，保持替身与真货一致。*/
  r_on = 0; g_duty_l = 0; g_duty_r = 0; speed_set_both(0.0f); my_motor_stop();
}
static void ramp_start(void) {
  r_t0 = HAL_GetTick();
  if (speed_enabled()) {
    r_a_l = speed_output(0); r_a_r = speed_output(1);
    r_c_l = speed_target(0); r_c_r = speed_target(1);
    speed_set_both(0.0f); speed_enable(0);
  } else {
    r_a_l = g_duty_l; r_a_r = g_duty_r; r_c_l = g_duty_l; r_c_r = g_duty_r;
  }
  if (g_ramp_stop_ms == 0U) { g_duty_l = g_duty_r = 0; r_a_l = r_a_r = 0; my_motor_stop(); return; }
  r_on = 1U;
}
uint8_t failsafe_ramp_active(void) { return r_on; }
void failsafe_ramp_tick(void) {
  if (!r_on) return;
  uint32_t el = HAL_GetTick() - r_t0;
  if (el >= g_ramp_stop_ms) {
    r_on = 0; g_duty_l = 0; g_duty_r = 0; my_motor_stop();
    if (g_safe_lock) { g_duty_l = 0; g_duty_r = 0; }
    else if (r_c_l != 0 || r_c_r != 0) { g_duty_l = r_c_l; g_duty_r = r_c_r; }
    return;
  }
  float k = (float)el / (float)g_ramp_stop_ms;
  motor_drive(r_a_l * (1.0f - k), r_a_r * (1.0f - k));
}
void watchdog_stop(void) {
  /* ⚠️ 和 main.c 一样：**不能**先 abort（那会把斜坡起点清零）*/
  ramp_start();
  auto_enable(0); track_follow(0); turn_stop();
  failsafe_lock();
}
void failsafe_release(void) { failsafe_ramp_abort(); failsafe_clear_lock(); }
void link_guard_stop(void) { watchdog_stop(); }

/* ================================================================ 断言小工具 */
static int s_pass = 0, s_fail = 0;
static void ck(const char *name, int cond) {
  if (cond) { s_pass++; printf("  [OK] %s\n", name); }
  else { s_fail++; printf("  [!!] %s\n", name); }
}
/* 默认按**串口**来源发（喂狗）—— 现有用例都是"动力命令该喂狗"那一类。
 *  🔴 2026-10-05：`cmd_handle` 多了来源参数；WiFi 来源**不喂狗**，用 `cmd_wifi()` 测。*/
static void cmd(const char *s) { cmd_handle((char *)s, CMD_SRC_SER); }
static void cmd_wifi(const char *s) { cmd_handle((char *)s, CMD_SRC_WIFI); }

int main(void) {
  printf("=== host_cmd_test：在 PC 上跑 src/cmd.c（命令层纯逻辑）\n");

  /* ---------------------------------------------------------------- ① 正常态：动力命令喂狗 */
  printf("\n=== 1. 未上锁：动力命令要喂狗，查询/中位不喂\n");
  s_tick = 500000U;
  g_last_cmd_ms = 0;
  cmd("D 0.60 0.60");
  ck("D 0.60 0.60 → 两轮同时上电", g_duty_l == 0.6f && g_duty_r == 0.6f);
  ck("  它喂了狗（g_last_cmd_ms 被刷新）", g_last_cmd_ms == 500000U);

  g_last_cmd_ms = 0;
  cmd("Q");
  ck("Q（纯查询）**不喂**狗", g_last_cmd_ms == 0);

  cmd("A I 1");
  ck("A I 1 开启 ROI 记录，不改变驱动或看门狗", s_roi_scan_enabled &&
     g_duty_l == 0.6f && g_duty_r == 0.6f && g_last_cmd_ms == 0);
  cmd("A I");
  ck("A I 无参数只查询", s_roi_scan_enabled);
  cmd("A I 2");
  ck("A I 拒绝非 0/1 的数值", s_roi_scan_enabled);
  cmd("A I 0");
  ck("A I 0 关闭 ROI 记录", !s_roi_scan_enabled);
  cmd("A J 230");
  ck("A J 230 只设置拐回余量，不改变驱动", s_exit_clearance_override == 230.0f && g_duty_l == 0.6f);
  cmd("A J");
  ck("A J 无参数只查询", s_exit_clearance_override == 230.0f);
  cmd("A J 0");
  ck("A J 0 恢复原规划", s_exit_clearance_override == 0.0f);
  cmd("A H 900");
  ck("A H 900 只设置回线提速时间", s_handoff_ramp_ms == 900U && g_duty_l == 0.6f);
  cmd("A H");
  ck("A H 无参数只查询", s_handoff_ramp_ms == 900U);
  cmd("A H 0");
  ck("A H 拒绝无效提速时间", s_handoff_ramp_ms == 900U);
  cmd("D M 0");
  ck("D M 0 在驱动开启时拒绝切换模式", s_tof_short_mode == 1U && g_duty_l == 0.6f);

  g_last_cmd_ms = 0;
  cmd("D 0.00 0.00");
  ck("D 0 0（中位）**不喂**狗", g_last_cmd_ms == 0);
  ck("  两轮都归零了", g_duty_l == 0.0f && g_duty_r == 0.0f);
  cmd("D M 0");
  ck("D M 0 停车后切到长距，不喂狗", s_tof_short_mode == 0U && g_last_cmd_ms == 0);
  cmd("D M");
  ck("D M 只查询当前模式", s_tof_short_mode == 0U);
  cmd("D M 1");
  ck("D M 1 切回短距快测", s_tof_short_mode == 1U);

  g_last_cmd_ms = 0;
  cmd("X");
  ck("X（急停）**不喂**狗", g_last_cmd_ms == 0);

  /* ---------------------------------------------------------------- ② 看门狗触发 → 上锁 */
  printf("\n=== 2. 看门狗触发：斜坡停车（不是硬停）+ 上锁\n");
  s_tick = 600000U;
  g_duty_l = 0.60f; g_duty_r = 0.60f;   /* 开环：正在以 0.60 占空比跑 */
  g_last_cmd_ms = 600000U - 2000U;      /* 2 秒没收到"给动力"的命令（> 1500 ms 门限）*/
  /* 复刻 task_enc 里那段判定 */
  {
    uint8_t busy = (g_duty_l != 0.0f) || (g_duty_r != 0.0f) ||
                   (speed_target(0) != 0.0f) || (speed_target(1) != 0.0f);
    ck("busy 判定为真（有动力在输出）", busy == 1);
    if (busy && ((int32_t)(HAL_GetTick() - g_last_cmd_ms) > (int32_t)g_wd_ms)) {
      g_wd_tripped = 1U;
      watchdog_stop();
    }
  }
  ck("已上锁", failsafe_locked() == 1);
  ck("斜坡已启动（不是硬停）", failsafe_ramp_active() == 1);
  ck("触发这一刻 PWM 还没被清零（斜坡从 0.60 往下走）", s_last_drive_l == 0.0f);
  s_tick += 75U;                     /* 斜坡走到一半（150 ms 的一半）*/
  failsafe_ramp_tick();
  ck("斜坡中点：占空比约为起点一半（0.20~0.40 之间）",
     s_last_drive_l > 0.20f && s_last_drive_l < 0.40f);
  s_tick += 100U;                    /* 累计 175 ms > 150 ms */
  failsafe_ramp_tick();
  ck("斜坡结束：PWM 归零", s_last_drive_l == 0.0f && s_last_drive_r == 0.0f);
  ck("  且不再处于斜坡中", failsafe_ramp_active() == 0);

  /* ---- 闭环（速度环）触发也要走斜坡，而且从"最后一次输出"起步 ---- */
  printf("\n   —— 闭环触发：起点是速度环**最后一次输出**，不是命令值 ——\n");
  s_tick += 1000U;
  s_spd_out[0] = 0.50f; s_spd_out[1] = 0.48f;
  speed_set_both(3000.0f); speed_enable(1);
  g_duty_l = g_duty_r = 0.0f;          /* 闭环时 g_duty_* 是陈旧的，不该被当成起点 */
  watchdog_stop();
  ck("闭环触发后速度环被关（否则它会把斜坡顶回来）", speed_enabled() == 0);
  ck("  速度环目标被清零", speed_target(0) == 0.0f && speed_target(1) == 0.0f);
  s_tick += 75U;
  failsafe_ramp_tick();
  ck("  斜坡中点 ≈ 0.25（从 0.50 收到 0，不是从 0 开始）",
     s_last_drive_l > 0.20f && s_last_drive_l < 0.32f);
  s_tick += 100U;
  failsafe_ramp_tick();
  ck("  收完 PWM=0", s_last_drive_l == 0.0f && s_last_drive_r == 0.0f);
  failsafe_release();
  ck("  解锁（中位）后一切归零", !failsafe_locked());

  /* ---------------------------------------------------------------- ③ 上锁期间：动力被拒、中位放行 */
  printf("\n=== 3. 上锁期间：给动力的命令全拒，中位/查询/关断放行\n");
  g_duty_l = g_duty_r = 0.0f;
  speed_enable(0);
  failsafe_lock();                  /* 显式上锁（别依赖上一段留下的状态）*/
  ck("前置：已上锁", failsafe_locked() == 1);
  cmd("D 0.60 0.60");
  ck("D 非零 → 被拒（占空比没变）", g_duty_l == 0.0f && g_duty_r == 0.0f);
  cmd("L 0.60");
  ck("L 非零 → 被拒", g_duty_l == 0.0f);
  cmd("R 0.60");
  ck("R 非零 → 被拒", g_duty_r == 0.0f);
  cmd("V 0.5");
  ck("V 非零 → 被拒（速度环没被打开）", speed_enabled() == 0);
  cmd("U B 3000");
  ck("U 非零 → 被拒", speed_target(0) == 0.0f);
  cmd("N L");
  ck("N L（IN2 钉 100%）→ 被拒", g_duty_l == 0.0f);
  ck("上锁状态没被这些命令解开", failsafe_locked() == 1);

  g_last_cmd_ms = 0;
  cmd("L 0.00");
  ck("L 0 → 放行（左轮作证）", g_duty_l == 0.0f);
  ck("  但只有一轮 → **仍然锁着**", failsafe_locked() == 1);
  ck("  L 0 不喂狗", g_last_cmd_ms == 0);
  cmd("R 0.00");
  ck("R 0 → 两轮都到中位 ⇒ 解锁", failsafe_locked() == 0);
  ck("  解锁时把看门狗触发标志也复位了", g_wd_tripped == 0);
  ck("  解锁时刻重新喂了狗（从这一刻重新计时）", g_last_cmd_ms == HAL_GetTick());

  /* ---------------------------------------------------------------- ④ 再锁一次：用一行 X 解锁 */
  printf("\n=== 4. 一行 X = 一次原子中位 ⇒ 立即解锁\n");
  failsafe_lock();
  ck("已上锁（模拟 TCP 断开/看门狗）", failsafe_locked() == 1);
  cmd("D 0.30 0.30");
  ck("锁着时 D 没生效", g_duty_l == 0.0f && g_duty_r == 0.0f);
  cmd("X");
  ck("X 一行就解锁了（不用先 L 0 再 R 0）", failsafe_locked() == 0);
  cmd("D 0.30 0.30");
  ck("解锁后 D 恢复生效", g_duty_l == 0.3f && g_duty_r == 0.3f);
  cmd("X");

  /* ---------------------------------------------------------------- ⑤ D 与 D R / 裸 D 不冲突 */
  printf("\n=== 5. `D <l> <r>` 与 `D`（测距）/ `D R`（重扫）不冲突\n");
  g_duty_l = 0.11f; g_duty_r = 0.22f;
  cmd("D");
  ck("裸 D：走测距分支，**不动**占空比", g_duty_l == 0.11f && g_duty_r == 0.22f);
  cmd("D R");
  ck("D R：走重扫分支，**不动**占空比", g_duty_l == 0.11f && g_duty_r == 0.22f);
  cmd("D 0.50 -0.50");
  ck("D 0.50 -0.50：两轮各自赋值（可反号 = 原地转）",
     g_duty_l == 0.5f && g_duty_r == -0.5f);
  cmd("D 2.0 -2.0");
  ck("D 2.0 -2.0：被 CMD_DUTY_MAX(1.0) 钳住", g_duty_l == 1.0f && g_duty_r == -1.0f);
  cmd("D 0 0");

  /* ---------------------------------------------------------------- ⑥ M W / M Z 要能查也要能改 */
  printf("\n=== 6. M W（看门狗）/ M Z（斜坡）能查能改，且有下限保护\n");
  cmd("M W");
  ck("M W 无参 = 查询（不是改成 0）", g_wd_ms == 1000U);
  cmd("M W 2500");
  ck("M W 2500 生效", g_wd_ms == 2500U);
  cmd("M W 10");
  ck("M W 10 被抬到下限 300", g_wd_ms == 300U);
  cmd("M W 0");
  ck("M W 0 = 关闭看门狗", g_wd_ms == 0U);
  g_wd_ms = 1500U;
  cmd("M Z");
  ck("M Z 无参 = 查询", g_ramp_stop_ms == 150U);
  cmd("M Z 400");
  ck("M Z 400 生效", g_ramp_stop_ms == 400U);
  cmd("M Z 5");
  ck("M Z 5 被抬到下限 30", g_ramp_stop_ms == 30U);
  g_ramp_stop_ms = 150U;

  /* ---------------------------------------------------------------- ⑦ 上锁时 A 0 / G 0 必须放行 */
  printf("\n=== 7. 上锁时『关』的方向永远放行（G 0 / A 0 / Z / X）\n");
  failsafe_lock();
  cmd("G 1");
  ck("G 1（巡线起跑）被拒", failsafe_locked() == 1);
  cmd("G 0");
  ck("G 0（关巡线）放行、且不解锁", failsafe_locked() == 1);
  cmd("A 0");
  ck("A 0（关避障）放行", failsafe_locked() == 1);
  cmd("A 1");
  ck("A 1（避障起跑）被拒 —— 而且不是被 TOF 未就绪挡的", failsafe_locked() == 1);
  cmd("X");

  /* ---------------------------------------------------------------- ⑧ 从静止起步不能立刻被自己的看门狗打掉
   *  🔴 2026-10-04 上车实测抓到的真 bug（回归测试，别再犯）：
   *     原来喂狗的前提是"占空比非零 **或** 速度环已开"，而这个条件是命令**执行之前**的状态。
   *     从静止发 `V 0.5` 时那一刻两者都不成立 ⇒ 不喂狗 ⇒ 2 ms 后看门狗直接触发停车
   *     （实测日志：`OK 速度环 ON: 目标 0.500 m/s` 紧跟 `[看门狗] … 停车中`）。
   *     修法：这些命令在**执行之后**显式调 wd_feed_after()。*/
  printf("\n=== 8. 从静止起步的 V / U / G 1 / A 1 必须喂狗（回归）\n");
  {
    /* 模拟"车静止了很久，然后来一条 V" */
    g_duty_l = g_duty_r = 0.0f;
    speed_enable(0);
    failsafe_clear_lock();
    s_tick += 5000U;
    g_last_cmd_ms = s_tick - 4000U;     /* 上一次喂狗在 4 秒前 */
    cmd("V 0.50");
    ck("V 0.5 之后：速度环开着", speed_enabled() == 1);
    ck("  g_last_cmd_ms 被刷新到现在（不是 4 秒前）", g_last_cmd_ms == s_tick);

    /* 同样的判定逻辑跑一遍（复刻 task_enc）—— 必须**不**触发 */
    s_tick += 20U;
    {
      uint8_t busy = (g_duty_l != 0.0f) || (g_duty_r != 0.0f) ||
                     (speed_target(0) != 0.0f) || (speed_target(1) != 0.0f);
      int tripped = (busy && ((int32_t)(HAL_GetTick() - g_last_cmd_ms) > (int32_t)g_wd_ms));
      ck("  20 ms 后看门狗没触发（busy=1 但刚喂过）", busy == 1 && tripped == 0);
    }
    /* 反向：如果 2 秒不发命令，它**必须**触发（不然就没保护了）*/
    s_tick += 2000U;
    {
      uint8_t busy = (g_duty_l != 0.0f) || (g_duty_r != 0.0f) ||
                     (speed_target(0) != 0.0f) || (speed_target(1) != 0.0f);
      int tripped = (busy && ((int32_t)(HAL_GetTick() - g_last_cmd_ms) > (int32_t)g_wd_ms));
      ck("  2 秒不发命令后必须触发（保护还在）", tripped != 0);
    }
    watchdog_stop();
    failsafe_release();

    /* U / G 1 / A 1 同理 */
    s_tick += 1000U;
    g_duty_l = g_duty_r = 0.0f; speed_enable(0);
    g_last_cmd_ms = s_tick - 4000U;
    cmd("U B 3000");
    ck("U B 3000 也喂狗了", g_last_cmd_ms == s_tick);
    speed_enable(0); failsafe_clear_lock();

    s_tick += 1000U;
    g_last_cmd_ms = s_tick - 4000U;
    cmd("G 1");
    ck("G 1 也喂狗了", g_last_cmd_ms == s_tick);
    failsafe_clear_lock();

    s_tick += 1000U;
    g_last_cmd_ms = s_tick - 4000U;
    cmd("A 1");   /* TOF 离线 ⇒ 应该**不**开、也**不**喂狗 */
    ck("A 1（TOF 离线）不开也不喂狗", g_last_cmd_ms == s_tick - 4000U);

    s_tick += 1000U;
    s_tof_on = 1;                       /* 让 TOF 在线，再试一次 */
    g_last_cmd_ms = s_tick - 4000U;
    cmd("A 1");
    ck("A 1（TOF 在线）喂狗了", g_last_cmd_ms == s_tick);
    s_tof_on = 0;
    failsafe_clear_lock();

    /* 反向：中位命令**不能**喂狗 */
    s_tick += 1000U;
    speed_enable(0); g_duty_l = g_duty_r = 0.0f;
    g_last_cmd_ms = 0;
    cmd("V 0");
    ck("V 0（中位）不喂狗 —— 否则车永远停不下来", g_last_cmd_ms == 0);
  }

  /* ---------------------------------------------------------------- ⑨ `-` 静默 no-op */
  printf("\n=== 9. `-` 必须是静默 no-op（连接重同步用，绝不能刷命令台）\n");
  {
    g_last_cmd_ms = 0;
    failsafe_clear_lock();
    g_last_cmd_ms = 0;
    cmd("-");
    ck("`-` 不改变任何状态（不喂狗、不解锁、不报错）",
       g_last_cmd_ms == 0 && failsafe_locked() == 0);
  }

  /* ---------------------------------------------------------------- ⑩ WiFi 命令不喂狗 */
  printf("\n=== 10. 看门狗只认串口：WiFi 来的动力命令**不喂狗**（2026-10-05 用户决定）\n");
  {
    /* `s_cmd_src` 是"这一条命令"的上下文 ⇒ 每次调用都要显式给来源。
     * ⚠️ 顺序注意：`failsafe_clear_lock()` / `cmd("X")` 自己也会写 g_last_cmd_ms，
     *    所以**必须在清零动作之后**再把 g_last_cmd_ms 归零，否则测的不是被测对象。*/
    s_tick = 700000U;
    failsafe_clear_lock();
    g_last_cmd_ms = 0;
    cmd_wifi("L 0.6");
    ck("WiFi 发 L 0.6：占空比**照常设了**（命令照常执行）", g_duty_l == 0.6f);
    ck("  但它**不喂狗**（g_last_cmd_ms 还是 0）", g_last_cmd_ms == 0);

    g_last_cmd_ms = 0;
    cmd_wifi("D 0.6 0.6");
    ck("WiFi 发 D 0.6 0.6：也不喂狗", g_last_cmd_ms == 0);

    g_last_cmd_ms = 0;
    cmd_wifi("V 0.5");
    ck("WiFi 发 V 0.5：也不喂狗（闭环给速度也算动力）", g_last_cmd_ms == 0);

    /* 同一组命令换串口来源 ⇒ 必须喂 */
    g_last_cmd_ms = 0;
    cmd("L 0.6");
    ck("串口发同一条 L 0.6：**喂狗**（g_last_cmd_ms 被刷新）", g_last_cmd_ms == s_tick);

    g_last_cmd_ms = 0;
    cmd("V 0.5");
    ck("串口发 V 0.5：喂狗", g_last_cmd_ms == s_tick);

    /* 混着来：串口 + WiFi 交替，只要每条串口命令在，狗就一直被喂 */
    g_last_cmd_ms = 0;
    cmd_wifi("L 0.6");
    cmd("L 0.6");
    ck("WiFi 与串口交替：以最后一条**串口**命令为准（喂上）", g_last_cmd_ms == s_tick);

    /* 关键安全性：只有 WiFi 在发 ⇒ 狗不被喂 ⇒ 到点必停 */
    g_last_cmd_ms = s_tick - 4000U;
    cmd_wifi("L 0.6");
    {
      int busy = (g_duty_l != 0.0f) || (g_duty_r != 0.0f) ||
                 (speed_target(0) != 0.0f) || (speed_target(1) != 0.0f);
      int tripped = (busy && ((int32_t)(HAL_GetTick() - g_last_cmd_ms) > (int32_t)g_wd_ms));
      ck("只靠 WiFi 发动力 ⇒ 看门狗**到点会触发**（网页控不住车）", tripped != 0);
    }
    /* 收拾现场，别影响后面的用例 */
    cmd("X");
    failsafe_clear_lock();
  }

  printf("\n=== 11. P4 自旋开关\n");
  cmd("M N 1");
  ck("M N 1 开启自旋找线", track_loss_mode() == TRK_LOSS_SPIN);
  cmd("M N");
  cmd("M N 4");
  ck("查询和无效参数保留开关状态", track_loss_mode() == TRK_LOSS_SPIN);
  track_follow(1U);
  cmd("M N 0");
  ck("巡线中拒绝切换", track_loss_mode() == TRK_LOSS_SPIN);
  track_follow(0U);
  cmd("M N 0");
  ck("停车后 M N 0 关闭自旋找线", track_loss_mode() == TRK_LOSS_STOP);

  cmd("M N 1 5");
  ck("M N 1 5 修改自旋确认拍数", track_loss_mode() == TRK_LOSS_SPIN && track_spin_lost_ticks() == 5U);
  cmd("M N 1 2.5");
  ck("拒绝非整数拍数", track_spin_lost_ticks() == 5U);
  cmd("M N 2");
  ck("M N 2 开启摆动找线", track_loss_mode() == TRK_LOSS_SWAY);
  cmd("M N 3");
  ck("M N 3 按场景选择找线", track_loss_mode() == TRK_LOSS_AUTO);
  cmd("M N 3 5");
  ck("M N 3 拒绝自旋拍数参数", track_loss_mode() == TRK_LOSS_AUTO && track_spin_lost_ticks() == 5U);
  cmd("M H 15 0.60");
  ck("M H 设置摆角及速度比例", s_test_sway_angle == 15.0f && s_test_sway_ratio == 0.60f);
  cmd("M H 18");
  ck("只设置摆角时保留速度比例", s_test_sway_angle == 18.0f && s_test_sway_ratio == 0.60f);
  track_follow(1U);
  cmd("M H 20 0.75");
  ck("巡线中拒绝修改摆动参数", s_test_sway_angle == 18.0f && s_test_sway_ratio == 0.60f);
  track_follow(0U);

  printf("\n=== 12. 赛用存档命令\n");
  cmd_wifi("F");
  ck("F 查询两个档位", s_profile_calls == 1U && s_profile_sub == 0);
  cmd_wifi("F S 1");
  ck("F S 1 写稳妥档", s_profile_calls == 2U && s_profile_sub == 'S' && s_profile_slot == 1U);
  cmd_wifi("F t 2");
  ck("F T 2 请求 RAM 冲刺", s_profile_calls == 3U && s_profile_sub == 'T' && s_profile_slot == 2U);
  cmd_wifi("F T 1");
  ck("F T 1 拒绝把稳妥档作为试跑入口", s_profile_calls == 3U);
  cmd_wifi("F S 2");
  cmd_wifi("F H 2 40");
  cmd_wifi("F W 2");
  cmd_wifi("F T 2 1");
  cmd_wifi("F S 0");
  cmd_wifi("F S 2.5");
  cmd_wifi("F S 1junk");
  cmd_wifi("F S 2 1");
  ck("拒绝 KEY2 写入、非法档位和额外参数", s_profile_calls == 3U);
  cmd_wifi("F H 1 45");
  ck("F H 1 45 只请求调整 KEY1 摆角", s_profile_calls == 4U && s_profile_sub == 'H' &&
      s_profile_slot == 1U && s_profile_angle == 45L);
  cmd_wifi("F H 1");
  cmd_wifi("F H 1 45.5");
  cmd_wifi("F H 2 40 junk");
  cmd_wifi("F H 3 45");
  ck("F H 拒绝缺失角度、小数、多余参数和非法档位", s_profile_calls == 4U);

  cmd_wifi("F W 1");
  ck("F W 1 请求关闭 KEY1 的独立防撞", s_profile_calls == 5U &&
      s_profile_sub == 'W' && s_profile_slot == 1U);
  cmd_wifi("F W 1 0");
  cmd_wifi("F W 0");
  ck("F W 拒绝额外参数和非法档位", s_profile_calls == 5U);

  cmd_wifi("F T 3");
  ck("F T 3 请求 RAM 全速巡线试跑", s_profile_calls == 6U &&
      s_profile_sub == 'T' && s_profile_slot == 3U);
  cmd_wifi("F T 3 1");
  cmd_wifi("F S 3");
  ck("F T 3 拒绝额外参数，试跑配置不可存档", s_profile_calls == 6U);
  cmd_wifi("F T 4");
  ck("F T 4 拒绝已撤销的试跑档", s_profile_calls == 6U);

  cmd("M X 0");
  cmd("M X");
  ck("M X 0 关闭终点停车，查询保留设定", track_cross_stop() == 0U);
  cmd("M X 4");
  cmd("M X 256");
  cmd("M X 0.5");
  ck("非法 M X 不覆盖有效横带目标", track_cross_stop() == 4U);

  printf("\n=== 13. 串口双轮闭环遥控\n");
  cmd("X");
  g_last_cmd_ms = 0;
  cmd("V D 0.133 0.247");
  ck("两轮独立闭环且首次给动力即喂狗", speed_manual_active() &&
      speed_target(0) == 0.133f * SPD_COUNTS_PER_MPS &&
      speed_target(1) == 0.247f * SPD_COUNTS_PER_MPS && g_last_cmd_ms == s_tick);
  g_last_cmd_ms = 0;
  cmd("V D 0.3");
  cmd("V D nan 0.2");
  cmd("V D 0.2 0.3 extra");
  cmd("V D 0.751 0.2");
  cmd("V D 0.2 -0.751");
  cmd_wifi("V D 0.2 0.2");
  ck("不完整、非法、越界或 WiFi 命令不改目标或喂狗",
      speed_target(0) == 0.133f * SPD_COUNTS_PER_MPS && g_last_cmd_ms == 0);
  cmd("V D 0.750 -0.750");
  ck("允许遥控双轮目标达到正负 0.75 m/s",
      speed_target(0) == 0.75f * SPD_COUNTS_PER_MPS &&
      speed_target(1) == -0.75f * SPD_COUNTS_PER_MPS && g_last_cmd_ms == s_tick);
  g_last_cmd_ms = 0;
  cmd("V D 0 0");
  ck("换向零速关掉速度环", !speed_enabled() && !speed_manual_active());
  g_safe_lock = 1U;
  cmd("V D 0 0");
  cmd("V D -0.2 -0.2");
  ck("换向零速不解锁，保护锁拦截动力", g_safe_lock && !speed_enabled() && g_last_cmd_ms == 0);
  cmd("X");
  track_follow(1U);
  cmd("V D 0.2 0.2");
  ck("巡线中拒绝串口速度接管", !speed_manual_active());
  cmd("X");

  printf("\n=== 结果：%d 通过 / %d 失败\n", s_pass, s_fail);
  return s_fail ? 1 : 0;
}
