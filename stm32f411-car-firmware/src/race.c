#include "race.h"
#include "app.h"
#include "auto.h"
#include "blackbox.h"
#include "bsp.h"
#include "esp8266.h"
#include "hmi.h"
#include "imu.h"
#include "odom.h"
#include "speed.h"
#include "tof.h"
#include "track.h"
#include "turn.h"
#include <ctype.h>
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
  float base, track_kp, track_kd, steer_max, slew, yaw_k;
  float sway_deg, sway_ratio, spin, spin_slow, spin_deg;
  float speed_kp, speed_ki, speed_kd, ff, int_max, ramp, duty;
  float turn_cps, turn_tol, turn_pred;
  float avoid_speed, avoid_deg, diag, para, reserve, rejoin, exit_clearance;
  uint32_t lost_ms, turn_ms, handoff_ms;
  uint16_t obstacle_mm, wall_mm;
  uint8_t yaw_on, loss_mode, spin_ticks, damp, crosses;
  uint8_t right, redo, roi, short_mode, wall_on;
} race_profile_t;

typedef struct {
  uint32_t version, slot;
  race_profile_t profile;
  uint32_t checksum;
  uint8_t reserved[256U - sizeof(race_profile_t) - 4U * sizeof(uint32_t)];
  uint32_t committed;
} profile_record_t;

_Static_assert(sizeof(profile_record_t) == 256U, "Flash record stride");
#define PROFILE_VERSION 1U
#define PROFILE_COMMITTED 0x52414345U
#define SELECTION_IDLE_MS 10000U
#define RACE_KEY2_TRIGGER_MM 280U
extern const uint8_t __race_profiles_start[];
extern const uint8_t __race_profiles_end[];

static race_profile_t s_profiles[2];
static uint8_t s_saved[2];
static uintptr_t s_next_record;
static uint8_t s_slot;
static uint8_t s_offline, s_pending_key;
static uint8_t s_test_ram;
static uint32_t s_selection_at;
static const char *s_status = "SELECT KEY 1 OR 2";
static uint8_t s_ready, s_running, s_result, s_start_line_missing;
static int32_t s_last_l, s_last_r, s_mileage_counts_x2;
static uint32_t s_last_tick, s_last_motion, s_started, s_elapsed;
static uint32_t s_live_mmps, s_peak_mmps;
static uint16_t s_stages[10];
static int8_t s_stage = -1;
static uint16_t s_result_crosses;
static uint8_t s_result_cross_target;
static uint16_t s_result_recovery[3];
static race_stop_reason_t s_stop_reason;
static uint32_t s_stop_elapsed;
static int8_t s_stop_stage;

static const char *const s_stop_names[] = {
  [RACE_STOP_FINISH] = "FINISH",
  [RACE_STOP_SERIAL_X] = "SERIAL-X",
  [RACE_STOP_WIFI_X] = "WIFI-X",
  [RACE_STOP_WATCHDOG] = "WATCHDOG",
  [RACE_STOP_TCP] = "TCP-LOST",
  [RACE_STOP_WALL] = "WALL",
  [RACE_STOP_STALL] = "STALL",
  [RACE_STOP_LINE_WHITE] = "LINE-WHITE",
  [RACE_STOP_LINE_IMU] = "LINE-IMU",
  [RACE_STOP_SWAY_TIMEOUT] = "SWAY-TIMEOUT",
  [RACE_STOP_SWAY_DISTANCE] = "SWAY-DIST",
  [RACE_STOP_SWAY_ANGLE] = "SWAY-ANGLE",
  [RACE_STOP_LINE_TIMEOUT] = "LINE-TIMEOUT",
  [RACE_STOP_RELOST] = "RELOST",
  [RACE_STOP_SPIN_ANGLE] = "SPIN-ANGLE",
  [RACE_STOP_AVOID_IMU] = "AVOID-IMU",
  [RACE_STOP_AVOID_TURN] = "AVOID-TURN",
  [RACE_STOP_AVOID_DISTANCE] = "AVOID-DIST",
  [RACE_STOP_AVOID_SEARCH] = "AVOID-SEARCH",
  [RACE_STOP_AVOID_LINE_OFF] = "AVOID-LINE-OFF",
  [RACE_STOP_AVOID_REPEAT] = "AVOID-REPEAT",
  [RACE_STOP_TRACK_COMMAND] = "TRACK-OFF",
  [RACE_STOP_AVOID_COMMAND] = "AVOID-OFF",
  [RACE_STOP_SPEED_COMMAND] = "SPEED-OFF",
  [RACE_STOP_SWEEP_END] = "SWEEP-END",
  [RACE_STOP_UNKNOWN] = "UNKNOWN",
};

void race_note_stop(race_stop_reason_t reason)
{
  if (!s_running || s_stop_reason != RACE_STOP_NONE) return;
  uint32_t now = bsp_millis();
  s_stop_reason = reason;
  s_stop_elapsed = now - s_started;
  s_stop_stage = auto_stage();
  bb_record_race_stop(now, s_stop_elapsed, s_stop_stage, s_stop_names[reason]);
}

static uint32_t profile_checksum(const profile_record_t *record)
{
  const uint8_t *bytes = (const uint8_t *)record;
  uint32_t crc = 0xFFFFFFFFU;
  for (size_t i = 0; i < offsetof(profile_record_t, checksum); ++i) {
    crc ^= bytes[i];
    for (unsigned bit = 0; bit < 8U; ++bit)
      crc = (crc >> 1) ^ ((crc & 1U) ? 0xEDB88320U : 0U);
  }
  return ~crc;
}

void race_init(void)
{
  s_next_record = (uintptr_t)__race_profiles_start;
  for (uintptr_t address = s_next_record;
       address + sizeof(profile_record_t) <= (uintptr_t)__race_profiles_end;
       address += sizeof(profile_record_t)) {
    const profile_record_t *record = (const profile_record_t *)address;
    /* Version is always written first. A partial record is never reused. */
    if (record->version == UINT32_MAX) break;
    s_next_record = address + sizeof(*record);
    if (record->committed == PROFILE_COMMITTED && record->version == PROFILE_VERSION &&
        record->slot < 2U && record->checksum == profile_checksum(record)) {
      s_profiles[record->slot] = record->profile;
      s_saved[record->slot] = 1U;
    }
  }
}

static void capture_profile(race_profile_t *p)
{
  p->base = track_speed();
  track_get_gains(&p->track_kp, &p->track_kd);
  track_get_limits(&p->steer_max, &p->slew, &p->lost_ms);
  track_get_yaw(&p->yaw_k, &p->yaw_on);
  track_get_sway(&p->sway_deg, &p->sway_ratio);
  track_p4_get(&p->spin, &p->spin_slow, &p->damp, &p->spin_deg);
  p->crosses = track_cross_stop();
  p->loss_mode = (uint8_t)track_loss_mode();
  p->spin_ticks = track_spin_lost_ticks();
  speed_get_gains(&p->speed_kp, &p->speed_ki, &p->speed_kd);
  speed_get_limits(&p->ff, &p->int_max, &p->ramp, &p->duty);
  turn_get_cfg(&p->turn_cps, &p->turn_tol, &p->turn_ms, &p->turn_pred);
  p->avoid_speed = auto_speed();
  p->obstacle_mm = auto_threshold();
  p->avoid_deg = auto_turn_deg();
  p->diag = auto_diag_mm();
  p->para = auto_para_mm();
  p->reserve = auto_reserve_mm();
  p->rejoin = auto_rejoin_limit_override_mm();
  p->exit_clearance = auto_exit_clearance_override_mm();
  p->handoff_ms = auto_handoff_ramp_ms();
  p->right = auto_dir_right();
  p->redo = auto_redo_max();
  p->roi = tof_roi_scan_enabled();
  p->short_mode = tof_short_mode();
  p->wall_on = wall_guard_on();
  p->wall_mm = wall_guard_mm();
}

static uint8_t profile_finite(const race_profile_t *p)
{
  const float values[] = {
    p->base, p->track_kp, p->track_kd, p->steer_max, p->slew, p->yaw_k,
    p->sway_deg, p->sway_ratio, p->spin, p->spin_slow, p->spin_deg,
    p->speed_kp, p->speed_ki, p->speed_kd, p->ff, p->int_max, p->ramp, p->duty,
    p->turn_cps, p->turn_tol, p->turn_pred, p->avoid_speed, p->avoid_deg,
    p->diag, p->para, p->reserve, p->rejoin, p->exit_clearance
  };
  for (unsigned i = 0; i < sizeof(values) / sizeof(values[0]); ++i)
    if (!isfinite(values[i])) return 0U;
  return 1U;
}

static uint8_t stationary(void)
{
  return !track_following() && !track_sweep_busy() && !turn_busy() &&
         !auto_avoid_active() && !failsafe_ramp_active() && !deadzone_busy() &&
         g_duty_l == 0.0f && g_duty_r == 0.0f &&
         speed_target(0) == 0.0f && speed_target(1) == 0.0f &&
         speed_output(0) == 0.0f && speed_output(1) == 0.0f &&
         bsp_millis() - s_last_motion >= 250U;
}

static const char *apply_profile(const race_profile_t *p);

static void apply_key2_sprint(void)
{
  auto_set_threshold(RACE_KEY2_TRIGGER_MM);
  track_set_sprint(TRK_SPRINT_TEST);
}

void race_profile_command(char sub, uint8_t slot, long angle_deg)
{
  if (sub == 0) {
    const race_profile_t *p = &s_profiles[0];
    if (s_saved[0])
      printf("OK  KEY1 %.3f m/s MX=%u MN=%u TOF=%u mm 摆角 ±%.1f° WALL=%u | KEY2 继承 KEY1\r\n",
             (double)p->base, p->crosses, p->loss_mode, p->obstacle_mm, (double)p->sway_deg,
             (unsigned)p->wall_on);
    else
      printf("OK  KEY1 EMPTY | KEY2 需要 KEY1\r\n");
    printf("    当前冲刺目标 %.2f m/s（0 = 关闭）\r\n", (double)track_sprint_speed());
    if (race_local() || s_pending_key)
      printf("LOCAL KEY%u %s | IMU=%u | LOCK=%u | WALL=%u STOP=%u\r\n",
                       (unsigned)(s_pending_key ? s_pending_key : s_slot), s_status, (unsigned)imu_calibrated(),
                       (unsigned)failsafe_locked(), (unsigned)wall_guard_on(),
                       (unsigned)wall_stopped());
    return;
  }
  if ((sub != 'S' && sub != 'H' && sub != 'W' && sub != 'T') ||
      (sub == 'T' ? (slot != 2U && slot != 3U) : slot != 1U)) {
    printf("ERR F | F T 2/3 | F S 1 | F H 1 <摆角> | F W 1\r\n");
    return;
  }
  if (sub != 'T' && s_test_ram) {
    printf("ERR RAM 试跑期间 KEY1 禁止写入，重启退出试跑\r\n");
    return;
  }
  if (!stationary()) {
    printf("ERR %s\r\n", sub == 'T' ? "PARK BEFORE LOAD" : "PARK BEFORE SAVE");
    return;
  }
  if (sub == 'T') {
    if (!s_saved[0]) {
      printf("ERR KEY1 EMPTY\r\n");
      return;
    }
    s_test_ram = 1U;
    track_set_sprint(TRK_SPRINT_OFF);
    const char *error = apply_profile(&s_profiles[0]);
    if (error != NULL) {
      printf("ERR %s\r\n", error);
      return;
    }
    if (slot == 3U)
      apply_key2_sprint();
    else
      track_set_sprint(TRK_SPRINT_NORMAL);
    track_set_loss_mode(TRK_LOSS_SPIN);
    printf("OK  TEST KEY2 RAM | 基准 %.2f m/s | 冲刺 %.2f m/s | TOF=%u mm | WALL=%u | MN1\r\n",
           (double)track_speed(), (double)track_sprint_speed(),
           (unsigned)auto_threshold(), (unsigned)wall_guard_on());
    return;
  }
  profile_record_t record;
  memset(&record, 0, sizeof(record));
  record.version = PROFILE_VERSION;
  record.slot = slot - 1U;
  if (sub != 'S') {
    if (!s_saved[record.slot]) {
      printf("ERR KEY%u EMPTY\r\n", (unsigned)slot);
      return;
    }
    if (sub == 'H' && (angle_deg < TRK_SWAY_MIN_DEG || angle_deg > TRK_SWAY_MAX_DEG)) {
      printf("ERR 摆角须为 %d–%d 度\r\n", TRK_SWAY_MIN_DEG, TRK_SWAY_MAX_DEG);
      return;
    }
    record.profile = s_profiles[record.slot];
    if (sub == 'H') record.profile.sway_deg = (float)angle_deg;
    else record.profile.wall_on = 0U;
  } else {
    capture_profile(&record.profile);
  }
  if (!profile_finite(&record.profile)) {
    printf("ERR INVALID PROFILE\r\n");
    return;
  }
  record.checksum = profile_checksum(&record);
  memset(record.reserved, 0xFF, sizeof(record.reserved));
  record.committed = PROFILE_COMMITTED;
  if (s_saved[record.slot] &&
      memcmp(&s_profiles[record.slot], &record.profile, sizeof(record.profile)) == 0) {
    if (sub == 'W') printf("OK  KEY%u WALL=0 ALREADY SAVED\r\n", (unsigned)slot);
    else printf("OK  KEY%u ALREADY SAVED\r\n", (unsigned)slot);
    return;
  }
  if (s_next_record + sizeof(record) > (uintptr_t)__race_profiles_end) {
    printf("ERR PROFILE FLASH FULL\r\n");
    return;
  }
  HAL_StatusTypeDef status = HAL_FLASH_Unlock();
  if (status == HAL_OK) {
    __HAL_FLASH_CLEAR_FLAG(FLASH_FLAG_EOP | FLASH_FLAG_OPERR | FLASH_FLAG_WRPERR |
                           FLASH_FLAG_PGAERR | FLASH_FLAG_PGPERR | FLASH_FLAG_PGSERR);
    const uint8_t *bytes = (const uint8_t *)&record;
    for (size_t off = 0; off < sizeof(record); off += sizeof(uint32_t)) {
      uint32_t word;
      memcpy(&word, bytes + off, sizeof(word));
      if (word == UINT32_MAX) continue;
      status = HAL_FLASH_Program(FLASH_TYPEPROGRAM_WORD, (uint32_t)(s_next_record + off), word);
      if (status != HAL_OK) break;
    }
    HAL_FLASH_Lock();
    if ((FLASH->ACR & FLASH_ACR_DCEN) != 0U) {
      __HAL_FLASH_DATA_CACHE_DISABLE();
      __HAL_FLASH_DATA_CACHE_RESET();
      __HAL_FLASH_DATA_CACHE_ENABLE();
    }
  }
  const profile_record_t *written = (const profile_record_t *)s_next_record;
  if (written->version != UINT32_MAX) s_next_record += sizeof(record);
  if (status != HAL_OK || memcmp(written, &record, sizeof(record)) != 0) {
    printf("ERR PROFILE WRITE FAILED\r\n");
    return;
  }
  s_profiles[record.slot] = record.profile;
  s_saved[record.slot] = 1U;
  if (sub == 'H') printf("OK  KEY%u 摆角 ±%ld° 已保存\r\n", (unsigned)slot, angle_deg);
  else if (sub == 'W') printf("OK  KEY%u WALL=0 SAVED\r\n", (unsigned)slot);
  else printf("OK  KEY%u SAVED\r\n", (unsigned)slot);
}

static const char *start_error(void)
{
  if (!tof_online()) return "CHECK TOF";
  if (!imu_online()) return "CHECK IMU";
  if (speed_stalled()) return "MOTOR STALL";
  return NULL;
}

static const char *apply_profile(const race_profile_t *p)
{
  const char *error = start_error();
  if (error != NULL) return error;
  if (tof_short_mode() != p->short_mode && !tof_set_short_mode(p->short_mode)) return "CHECK TOF";
  imu_calibrate();
  if (!imu_calibrated()) return "CHECK IMU";
  auto_enable(0U);
  auto_init();
  speed_set_gains(p->speed_kp, p->speed_ki, p->speed_kd);
  speed_set_limits(p->ff, p->int_max, p->ramp, p->duty);
  track_set_speed(p->base);
  track_set_gains(p->track_kp, p->track_kd);
  track_set_limits(p->steer_max, p->slew, p->lost_ms);
  track_set_yaw(p->yaw_k, p->yaw_on);
  track_set_cross_stop(p->crosses);
  track_set_loss_mode((track_loss_mode_t)p->loss_mode);
  track_set_spin_lost_ticks(p->spin_ticks);
  track_set_sway(p->sway_deg, p->sway_ratio);
  track_p4_set(p->spin, p->spin_slow, p->damp, p->spin_deg);
  turn_set_cfg(p->turn_cps, p->turn_tol, p->turn_ms, p->turn_pred);
  auto_set_speed(p->avoid_speed);
  auto_set_threshold(p->obstacle_mm);
  auto_set_turn_deg(p->avoid_deg);
  auto_set_diag_mm(p->diag);
  auto_set_para_mm(p->para);
  auto_set_reserve_mm(p->reserve);
  auto_set_rejoin_limit(p->rejoin);
  auto_set_exit_clearance_mm(p->exit_clearance);
  auto_set_handoff_ramp_ms(p->handoff_ms);
  auto_set_dir(p->right);
  auto_set_redo_max(p->redo);
  tof_set_roi_scan_enabled(p->roi);
  /* A saved profile may add protection. It must not turn off live protection. */
  uint8_t wall_on = wall_guard_on();
  if (!wall_on || p->wall_mm > wall_guard_mm()) wall_guard_set_mm(p->wall_mm);
  wall_guard_set(wall_on || p->wall_on);
  return NULL;
}

static const char *prepared_error(void)
{
  const char *error = start_error();
  if (error != NULL) return error;
  if (!imu_calibrated()) return "SELECT TO CAL IMU";
  if (wall_stopped()) return "WALL STOP";
  if (wall_guard_on()) {
    uint16_t mm = tof_read_mm();
    if (mm != TOF_MM_INVALID && mm < wall_guard_mm()) return "WALL BLOCKED";
  }
  return NULL;
}

static void reset_stats(void)
{
  s_elapsed = 0U;
  s_mileage_counts_x2 = 0;
  s_live_mmps = s_peak_mmps = 0U;
  s_stage = -1;
  memset(s_stages, 0, sizeof(s_stages));
  s_result = 0U;
}

static void start_stats(uint32_t now)
{
  reset_stats();
  s_stop_reason = RACE_STOP_NONE;
  bb_clear_race_stop();
  s_pending_key = 0U;
  s_started = now;
  s_running = 1U;
  s_status = "RUN";
}

uint8_t race_local(void) { return s_offline; }

uint8_t race_allow_serial(const char *line)
{
  while (*line == ' ' || *line == '\t') ++line;
  if (*line == '\0') return 0U;
  int cmd = toupper((unsigned char)*line++);
  while (*line == ' ' || *line == '\t') ++line;
  if (cmd == 'X') return *line == '\0';
  if (s_running || !stationary()) return 0U;
  int sub = toupper((unsigned char)*line);
  if (sub != 0) {
    ++line;
    while (*line == ' ' || *line == '\t') ++line;
    if (*line != '\0') return 0U;
  }
  return (sub == 0 && (cmd == 'Q' || cmd == 'I' || cmd == 'K' || cmd == 'F' ||
                       cmd == 'G' || cmd == 'D')) ||
         (cmd == 'E' && (sub == 0 || sub == 'R')) ||
         (cmd == 'O' && (sub == 'S' || sub == 'D' || sub == '1' || sub == '0')) ||
         (cmd == 'A' && (sub == 'C' || sub == 'W' || sub == 'P' || sub == 'T')) ||
         (cmd == 'D' && sub == 'M') || (cmd == 'J' && sub == 'C');
}

void race_odom_reset(void)
{
  s_last_l = odom_left_counts();
  s_last_r = odom_right_counts();
}

void race_key(uint8_t key)
{
  if ((key != KEY1 && key != KEY2 && key != KEY4) || s_running) return;
  if (s_pending_key) s_selection_at = bsp_millis();
  if (!stationary()) {
    s_status = "HOLD STILL";
    return;
  }
  if (key == KEY1 || key == KEY2) {
    s_pending_key = key;
    s_selection_at = bsp_millis();
    s_slot = 0U;
    s_ready = 0U;
    s_start_line_missing = 0U;
    track_set_sprint(TRK_SPRINT_OFF);
    reset_stats();
    if (!s_saved[0]) {
      s_status = "PROFILE EMPTY";
      return;
    }
    if (!race_local()) {
      esp_hold_reset();
      s_offline = 1U;
      g_tune = 0U;
      g_telemetry = 0U;
    }
    const char *error = apply_profile(&s_profiles[0]);
    s_selection_at = bsp_millis();
    s_ready = (error == NULL);
    if (s_ready) {
      s_slot = key;
      track_set_loss_mode(TRK_LOSS_SPIN);
      if (key == KEY2) apply_key2_sprint();
    }
    if (s_ready && failsafe_locked()) failsafe_release();
    if (s_ready) error = prepared_error();
    s_status = error != NULL ? error : "READY KEY4";
    return;
  }
  if (!s_ready) {
    if (!s_pending_key && !s_result) s_status = "SELECT KEY 1 OR 2";
    return;
  }
  const char *error = prepared_error();
  if (error != NULL) {
    s_status = error;
    return;
  }
  uint16_t grayscale[TRK_CHANNELS];
  track_read_all(grayscale);
  track_error(grayscale);
  s_start_line_missing = (track_channel_count() == 0U);
  if (s_start_line_missing) {
    s_status = "NO LINE";
    return;
  }
  s_ready = 0U;
  if (failsafe_locked()) failsafe_release();
  g_power_src = 0U;
  auto_enable(1U);
  track_follow(1U);
  start_stats(bsp_millis());
}

void race_tick(void)
{
  uint32_t now = bsp_millis();
  uint32_t dt = now - s_last_tick;
  int32_t left = odom_left_counts(), right = odom_right_counts();
  int32_t dl = left - s_last_l, dr = right - s_last_r;
  s_last_l = left;
  s_last_r = right;
  s_last_tick = now;
  if (dl != 0 || dr != 0) s_last_motion = now;
  if (!s_running) {
    if (s_pending_key && now - s_selection_at >= SELECTION_IDLE_MS) {
      s_pending_key = 0U;
      s_slot = 0U;
      s_ready = 0U;
      s_start_line_missing = 0U;
      s_status = "SELECT KEY 1 OR 2";
    }
    if (track_following()) {
      start_stats(now);
    } else if (s_ready) {
      const char *error = prepared_error();
      if (!stationary()) s_status = "HOLD STILL";
      else if (error != NULL) s_status = error;
      else s_status = s_start_line_missing ? "NO LINE" : "READY KEY4";
    }
    return;
  }

  s_elapsed = now - s_started;
  int32_t delta = labs(dl + dr);
  s_mileage_counts_x2 += delta;
  if (dt != 0U) {
    uint32_t sample = (uint32_t)((float)delta * 500000.0f / (SPD_COUNTS_PER_MPS * (float)dt));
    s_live_mmps = (4U * s_live_mmps + sample + 2U) / 5U;
    if (s_live_mmps > s_peak_mmps) s_peak_mmps = s_live_mmps;
  }
  int8_t stage = auto_stage();
  if (stage > 0 && stage < 10 && stage != s_stage) ++s_stages[stage];
  s_stage = stage;
  if (race_local() && track_following() && (!auto_enabled() || speed_stalled())) {
    race_note_stop(speed_stalled() ? RACE_STOP_STALL : RACE_STOP_UNKNOWN);
    track_follow(0U);
    s_status = speed_stalled() ? "ABORT STALL" : "ABORT AVOID";
  }
  if (!track_following()) {
    race_note_stop(RACE_STOP_UNKNOWN);
    s_elapsed = s_stop_elapsed;
    s_running = 0U;
    s_result = 1U;
    s_result_crosses = track_cross_count();
    s_result_cross_target = track_cross_stop();
    s_result_recovery[TRK_LOSS_STOP] = track_recovery_entries(TRK_LOSS_STOP);
    s_result_recovery[TRK_LOSS_SPIN] = track_recovery_entries(TRK_LOSS_SPIN);
    s_result_recovery[TRK_LOSS_SWAY] = track_recovery_entries(TRK_LOSS_SWAY);
    if (track_finished()) s_status = "FINISH";
    else if (wall_stopped()) s_status = "ABORT WALL";
    else if (strcmp(s_status, "RUN") == 0) s_status = "ABORT";
    if (race_local() && auto_enabled()) auto_enable(0U);
  }
}

#define LCD_LINES 9U
#define LCD_COLUMNS 2U
#define LCD_CELLS (LCD_LINES * LCD_COLUMNS)
#define LCD_TEXT_BYTES 48U
#define LCD_CELL_WIDTH 144U
#define LCD_COLUMN_GAP 12U
#define GLYPH_ROWS 16U
#define LCD_LINE_PITCH 25U
#define LCD_TEXT_HEIGHT ((LCD_LINES - 1U) * LCD_LINE_PITCH + GLYPH_ROWS)
#define LCD_TEXT_WIDTH (LCD_CELL_WIDTH * LCD_COLUMNS + LCD_COLUMN_GAP)
#define LCD_TEXT_X ((TFT_W - LCD_TEXT_WIDTH) / 2U)
#define LCD_TEXT_Y ((TFT_H - LCD_TEXT_HEIGHT) / 2U)

_Static_assert(LCD_TEXT_WIDTH <= TFT_W && LCD_TEXT_HEIGHT <= TFT_H, "Race display fits the panel");

static const uint8_t s_font['Z' - ' ' + 1][7] = {
  ['0' - ' '] = {0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E},
  ['1' - ' '] = {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E},
  ['2' - ' '] = {0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F},
  ['3' - ' '] = {0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E},
  ['4' - ' '] = {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02},
  ['5' - ' '] = {0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E},
  ['6' - ' '] = {0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E},
  ['7' - ' '] = {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08},
  ['8' - ' '] = {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E},
  ['9' - ' '] = {0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C},
  ['A' - ' '] = {0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11},
  ['B' - ' '] = {0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E},
  ['C' - ' '] = {0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E},
  ['D' - ' '] = {0x1E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x1E},
  ['E' - ' '] = {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F},
  ['F' - ' '] = {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10},
  ['G' - ' '] = {0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F},
  ['H' - ' '] = {0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11},
  ['I' - ' '] = {0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E},
  ['J' - ' '] = {0x07, 0x02, 0x02, 0x02, 0x12, 0x12, 0x0C},
  ['K' - ' '] = {0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11},
  ['L' - ' '] = {0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F},
  ['M' - ' '] = {0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11},
  ['N' - ' '] = {0x11, 0x19, 0x19, 0x15, 0x13, 0x13, 0x11},
  ['O' - ' '] = {0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E},
  ['P' - ' '] = {0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10},
  ['Q' - ' '] = {0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D},
  ['R' - ' '] = {0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11},
  ['S' - ' '] = {0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E},
  ['T' - ' '] = {0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04},
  ['U' - ' '] = {0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E},
  ['V' - ' '] = {0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04},
  ['W' - ' '] = {0x11, 0x11, 0x11, 0x15, 0x15, 0x1B, 0x11},
  ['X' - ' '] = {0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11},
  ['Y' - ' '] = {0x11, 0x11, 0x0A, 0x04, 0x04, 0x04, 0x04},
  ['Z' - ' '] = {0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F},
  ['.' - ' '] = {0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C},
  ['/' - ' '] = {0x01, 0x01, 0x02, 0x04, 0x08, 0x10, 0x10},
  ['-' - ' '] = {0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00},
  [':' - ' '] = {0x00, 0x0C, 0x0C, 0x00, 0x0C, 0x0C, 0x00},
};
#include "race_font.h"

static char s_wanted[LCD_CELLS][LCD_TEXT_BYTES];
static char s_drawn[LCD_CELLS][LCD_TEXT_BYTES];
static char s_cell_text[LCD_TEXT_BYTES];
static uint8_t s_cell, s_row;
static uint32_t s_refresh;

#define CELL(row, col) s_wanted[(row) * LCD_COLUMNS + (col)], LCD_TEXT_BYTES

void race_display_invalidate(void)
{
  memset(s_drawn, 0, sizeof(s_drawn));
  s_row = 0U;
}

static const char *display_status(void)
{
  static const struct { const char *status, *text; } messages[] = {
    {"SELECT KEY 1 OR 2", "请选择档"},
    {"READY KEY4", "KEY4 起跑"},
    {"PROFILE EMPTY", "档位空"},
    {"HOLD STILL", "请保持静止"},
    {"CHECK IMU", "检查 IMU"},
    {"SELECT TO CAL IMU", "重新标定 IMU"},
    {"CHECK TOF", "检查 TOF"},
    {"WALL STOP", "防撞锁定"},
    {"WALL BLOCKED", "前方有障碍"},
    {"MOTOR STALL", "电机堵转"},
    {"NO LINE", "未压黑线"},
    {"RUN", "行驶中"},
    {"FINISH", "完赛"},
    {"ABORT WALL", "防撞停车"},
    {"ABORT STALL", "堵转停车"},
    {"ABORT AVOID", "避障中止"},
    {"ABORT", "中止"},
  };
  for (size_t i = 0; i < sizeof(messages) / sizeof(messages[0]); ++i)
    if (strcmp(s_status, messages[i].status) == 0) return messages[i].text;
  return s_status;
}

static void format_speed(char *out, size_t len, const char *label, unsigned mmps)
{
  snprintf(out, len, "%s %u.%02u M/S", label, mmps / 1000U, mmps / 10U % 100U);
}

static void format_parameters(void)
{
  static const char *const loss_modes[] = {"停车", "自旋", "摆动", "按场景"};
  unsigned mode = (unsigned)track_loss_mode();
  unsigned angle = (unsigned)lroundf(auto_turn_deg());
  unsigned diag = (unsigned)lroundf(auto_diag_mm());
  unsigned clearance = (unsigned)lroundf(auto_exit_clearance_override_mm());
  unsigned lateral = (unsigned)lroundf(auto_diag_mm() * sinf(auto_turn_deg() * 0.01745329252f));

  snprintf(CELL(0, 0), "%s", s_slot == 1U ? "稳妥档参数" : s_slot == 2U ? "冲刺档参数" : "当前参数");
  snprintf(CELL(0, 1), "%s", display_status());
  float sprint = track_sprint_speed();
  format_speed(CELL(1, 0), sprint > 0.0f ? "冲刺" : "循迹",
               (unsigned)lroundf((sprint > 0.0f ? sprint : track_speed()) * 1000.0f));
  format_speed(CELL(1, 1), "绕行", (unsigned)lroundf(auto_speed() * 1000.0f));
  snprintf(CELL(2, 0), "触发 %u MM", (unsigned)auto_threshold());
  snprintf(CELL(2, 1), "斜行 %u MM", diag);
  if (clearance) snprintf(CELL(3, 0), "余量 %u MM", clearance);
  else snprintf(CELL(3, 0), "余量 沿用");
  snprintf(CELL(3, 1), "搜索 %u MM", (unsigned)lroundf(auto_rejoin_limit()));
  snprintf(CELL(4, 0), "转角 %u° 向%s", angle, auto_dir_right() ? "右" : "左");
  snprintf(CELL(4, 1), "提速 %lu MS", (unsigned long)auto_handoff_ramp_ms());
  snprintf(CELL(5, 0), "丢线 %u %s", mode, mode < 4U ? loss_modes[mode] : "-");
  snprintf(CELL(5, 1), "TOF %s", tof_short_mode() ? "短距快测" : "长距");
  snprintf(CELL(6, 0), "横移 %u MM", lateral);
  snprintf(CELL(6, 1), "终点 %u 条", (unsigned)track_cross_stop());
  if (wall_guard_on()) snprintf(CELL(7, 0), "防撞 %u MM", (unsigned)wall_guard_mm());
  else snprintf(CELL(7, 0), "防撞 关");
  snprintf(CELL(7, 1), "%s", race_local() ? "离线" : "");
  snprintf(CELL(8, 0), "KEY1 %s", s_saved[0] ? "稳妥" : "空档");
  snprintf(CELL(8, 1), "KEY2 %s", s_saved[0] ? "冲刺" : "空档");
}

static void format_performance(void)
{
  unsigned mm = (unsigned)((float)s_mileage_counts_x2 * 500.0f / SPD_COUNTS_PER_MPS);
  unsigned avg = s_elapsed != 0U ? (unsigned)((uint64_t)mm * 1000U / s_elapsed) : 0U;
  unsigned crosses = s_result ? s_result_crosses : track_cross_count();
  unsigned cross_target = s_result ? s_result_cross_target : track_cross_stop();
  unsigned stops = s_result ? s_result_recovery[TRK_LOSS_STOP] : track_recovery_entries(TRK_LOSS_STOP);
  unsigned spins = s_result ? s_result_recovery[TRK_LOSS_SPIN] : track_recovery_entries(TRK_LOSS_SPIN);
  unsigned sways = s_result ? s_result_recovery[TRK_LOSS_SWAY] : track_recovery_entries(TRK_LOSS_SWAY);

  snprintf(CELL(0, 0), "%s", s_result ? "整场成绩" : "本趟表现");
  snprintf(CELL(0, 1), "%s", display_status());
  snprintf(CELL(1, 0), "用时 %lu.%lu S", (unsigned long)(s_elapsed / 1000U),
           (unsigned long)(s_elapsed / 100U % 10U));
  snprintf(CELL(1, 1), "里程 %u.%02u M", mm / 1000U, mm / 10U % 100U);
  format_speed(CELL(2, 0), s_result ? "均速" : "速度", s_result ? avg : s_live_mmps);
  format_speed(CELL(2, 1), "峰值", s_peak_mmps);
  if (cross_target == 0U) snprintf(CELL(3, 0), "横带 %u", crosses);
  else snprintf(CELL(3, 0), "横带 %u/%u", crosses, cross_target);
  snprintf(CELL(3, 1), "避障成功 %u/%u", (unsigned)s_stages[8], (unsigned)s_stages[1]);
  snprintf(CELL(4, 0), "巡线接管 %u", (unsigned)s_stages[9]);
  snprintf(CELL(4, 1), "回线搜索 %u", (unsigned)s_stages[7]);
  snprintf(CELL(5, 0), "自旋 %u", spins);
  snprintf(CELL(5, 1), "摆动 %u", sways);
  snprintf(CELL(6, 0), "丢线停车 %u", stops);
  if (!s_result) snprintf(CELL(6, 1), "避障阶段 %u", s_stage < 0 ? 0U : (unsigned)s_stage);
  else snprintf(CELL(6, 1), "%s", s_slot == 1U ? "稳妥档" : s_slot == 2U ? "冲刺档" : "调试");
  snprintf(CELL(7, 0), "%s", s_result ? "KEY1 参数" : "");
  snprintf(CELL(7, 1), "%s", s_result ? "KEY2 参数" : "");
  if (s_result) {
    snprintf(CELL(8, 0), "%s", s_stop_names[s_stop_reason]);
    snprintf(CELL(8, 1), "%lu.%03luS 阶段 %d", (unsigned long)(s_stop_elapsed / 1000U),
             (unsigned long)(s_stop_elapsed % 1000U), (int)s_stop_stage);
  } else {
    s_wanted[8U * LCD_COLUMNS][0] = '\0';
    s_wanted[8U * LCD_COLUMNS + 1U][0] = '\0';
  }
}

static uint16_t next_display_char(const unsigned char **text)
{
  const unsigned char *p = *text;
  uint16_t ch = *p++;
  if (ch >= 0xC2U && ch <= 0xDFU && (p[0] & 0xC0U) == 0x80U) {
    ch = (uint16_t)(((ch & 0x1FU) << 6) | (*p++ & 0x3FU));
  } else if (ch >= 0xE0U && ch <= 0xEFU &&
             (p[0] & 0xC0U) == 0x80U && (p[1] & 0xC0U) == 0x80U) {
    ch = (uint16_t)(((ch & 0x0FU) << 12) | ((p[0] & 0x3FU) << 6) | (p[1] & 0x3FU));
    p += 2;
  }
  *text = p;
  return ch;
}

static uint16_t unicode_row(uint16_t ch, uint8_t row)
{
  size_t lo = 0U, hi = sizeof(race_font) / sizeof(race_font[0]);
  while (lo < hi) {
    size_t mid = lo + (hi - lo) / 2U;
    if (race_font[mid].codepoint < ch) lo = mid + 1U;
    else if (race_font[mid].codepoint > ch) hi = mid;
    else return race_font[mid].rows[row];
  }
  return 0U;
}

void race_display_tick(void)
{
  uint32_t now = bsp_millis();
  if (now - s_refresh >= 200U || s_refresh == 0U) {
    s_refresh = now;
    if (s_running || s_result) format_performance();
    else format_parameters();
    return;
  }
  if (s_row == 0U) {
    unsigned remaining = LCD_CELLS;
    while (strcmp(s_wanted[s_cell], s_drawn[s_cell]) == 0) {
      s_cell = (uint8_t)((s_cell + 1U) % LCD_CELLS);
      if (--remaining == 0U) return;
    }
    memcpy(s_cell_text, s_wanted[s_cell], sizeof(s_cell_text));
  }

  uint8_t pixels[LCD_CELL_WIDTH * 2U] = {0};
  uint16_t color = s_cell < LCD_COLUMNS ? C_CYAN : C_WHITE;
  const unsigned char *p = (const unsigned char *)s_cell_text;
  for (unsigned x = 0; *p; ) {
    uint16_t ch = next_display_char(&p);
    unsigned advance = ch <= 0x7FU ? 12U : (ch == 0xB0U ? 8U : 16U);
    if (x + advance > LCD_CELL_WIDTH) break;
    uint16_t bits = 0U;
    if (ch >= ' ' && ch <= 'Z') {
      if (s_row > 0U && s_row < 15U) {
        uint8_t ascii = s_font[ch - ' '][(s_row - 1U) / 2U];
        for (unsigned bit = 0; bit < 5U; ++bit)
          if ((ascii & (0x10U >> bit)) != 0U) bits |= (uint16_t)(0xC000U >> (bit * 2U));
      }
    } else {
      bits = unicode_row(ch, s_row);
    }
    for (unsigned bit = 0; bit < advance; ++bit) {
      if ((bits & (0x8000U >> bit)) != 0U) {
        unsigned offset = (x + bit) * 2U;
        pixels[offset] = (uint8_t)(color >> 8);
        pixels[offset + 1U] = (uint8_t)color;
      }
    }
    x += advance;
  }
  uint16_t x = (uint16_t)(LCD_TEXT_X + (s_cell % LCD_COLUMNS) * (LCD_CELL_WIDTH + LCD_COLUMN_GAP));
  uint16_t y = (uint16_t)(LCD_TEXT_Y + (s_cell / LCD_COLUMNS) * LCD_LINE_PITCH + s_row);
  if (!hmi_tft_row(x, y, pixels, LCD_CELL_WIDTH)) return;
  if (++s_row == GLYPH_ROWS) {
    memcpy(s_drawn[s_cell], s_cell_text, sizeof(s_cell_text));
    s_row = 0U;
    s_cell = (uint8_t)((s_cell + 1U) % LCD_CELLS);
  }
}
