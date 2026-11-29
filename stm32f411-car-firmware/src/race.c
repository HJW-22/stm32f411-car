#include "race.h"
#include "app.h"
#include "auto.h"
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
extern const uint8_t __race_profiles_start[];
extern const uint8_t __race_profiles_end[];

static race_profile_t s_profiles[2];
static uint8_t s_saved[2];
static uintptr_t s_next_record;
static uint8_t s_slot;
static const char *s_status = "SELECT KEY 1 OR 2";
static uint8_t s_ready, s_running, s_result, s_start_line_missing;
static int32_t s_last_l, s_last_r, s_mileage_counts_x2;
static uint32_t s_last_tick, s_last_motion, s_started, s_elapsed;
static uint32_t s_live_mmps, s_peak_mmps;
static uint16_t s_stages[10];
static int8_t s_stage = -1;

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

void race_profile_command(char sub, uint8_t slot)
{
  if (sub == 0) {
    char details[2][48];
    for (unsigned i = 0; i < 2U; ++i) {
      const race_profile_t *p = &s_profiles[i];
      if (s_saved[i])
        snprintf(details[i], sizeof(details[i]), "KEY%u %.3f m/s MX=%u MN=%u TOF=%u mm",
                 i + 1U, (double)p->base, p->crosses, p->loss_mode, p->obstacle_mm);
      else
        snprintf(details[i], sizeof(details[i]), "KEY%u EMPTY", i + 1U);
    }
    printf("OK  %s | %s\r\n", details[0], details[1]);
    if (s_slot) printf("LOCAL KEY%u %s | IMU=%u | LOCK=%u | WALL=%u STOP=%u\r\n",
                       (unsigned)s_slot, s_status, (unsigned)imu_calibrated(),
                       (unsigned)failsafe_locked(), (unsigned)wall_guard_on(),
                       (unsigned)wall_stopped());
    return;
  }
  if (sub != 'S' || (slot != 1U && slot != 2U)) {
    printf("ERR F S 1|2\r\n");
    return;
  }
  if (!stationary()) {
    printf("ERR PARK BEFORE SAVE\r\n");
    return;
  }
  profile_record_t record;
  memset(&record, 0, sizeof(record));
  record.version = PROFILE_VERSION;
  record.slot = slot - 1U;
  capture_profile(&record.profile);
  if (!profile_finite(&record.profile)) {
    printf("ERR INVALID PROFILE\r\n");
    return;
  }
  record.checksum = profile_checksum(&record);
  memset(record.reserved, 0xFF, sizeof(record.reserved));
  record.committed = PROFILE_COMMITTED;
  if (s_saved[record.slot] &&
      memcmp(&s_profiles[record.slot], &record.profile, sizeof(record.profile)) == 0) {
    printf("OK  KEY%u ALREADY SAVED\r\n", (unsigned)slot);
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
  printf("OK  KEY%u SAVED\r\n", (unsigned)slot);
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
  s_started = now;
  s_running = 1U;
  s_status = "RUN";
}

uint8_t race_local(void) { return s_slot != 0U; }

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
  if (!stationary()) {
    s_status = "HOLD STILL";
    return;
  }
  if (key == KEY1 || key == KEY2) {
    s_ready = 0U;
    s_start_line_missing = 0U;
    reset_stats();
    if (!s_saved[key - 1U]) {
      s_status = "PROFILE EMPTY";
      return;
    }
    if (!race_local()) {
      esp_hold_reset();
      g_tune = 0U;
      g_telemetry = 0U;
    }
    s_slot = key;
    const char *error = apply_profile(&s_profiles[key - 1U]);
    s_ready = (error == NULL);
    if (s_ready && failsafe_locked()) failsafe_release();
    if (s_ready) error = prepared_error();
    s_status = error != NULL ? error : "READY KEY4";
    return;
  }
  if (!s_ready) {
    if (!race_local()) s_status = "SELECT KEY 1 OR 2";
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
    track_follow(0U);
    s_status = speed_stalled() ? "ABORT STALL" : "ABORT AVOID";
  }
  if (!track_following()) {
    s_running = 0U;
    s_result = 1U;
    if (track_finished()) s_status = "FINISH";
    else if (wall_stopped()) s_status = "ABORT WALL";
    else if (strcmp(s_status, "RUN") == 0) s_status = "ABORT";
    if (race_local() && auto_enabled()) auto_enable(0U);
  }
}

#define LCD_LINES 10U
#define LCD_COLUMNS 20U
#define LCD_ROW_PIXELS (LCD_COLUMNS * 12U)
#define GLYPH_ROWS 14U
#define LCD_LINE_PITCH 22U
#define LCD_TEXT_HEIGHT ((LCD_LINES - 1U) * LCD_LINE_PITCH + GLYPH_ROWS)
#define LCD_TEXT_X ((TFT_W - LCD_ROW_PIXELS) / 2U)
#define LCD_TEXT_Y ((TFT_H - LCD_TEXT_HEIGHT) / 2U)

_Static_assert(LCD_ROW_PIXELS <= TFT_W && LCD_TEXT_HEIGHT <= TFT_H, "Race display fits the panel");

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
static char s_wanted[LCD_LINES][LCD_COLUMNS + 1U];
static char s_drawn[LCD_LINES][LCD_COLUMNS + 1U];
static char s_line_text[LCD_COLUMNS + 1U];
static uint8_t s_line, s_row;
static uint32_t s_refresh;

void race_display_invalidate(void)
{
  memset(s_drawn, 0, sizeof(s_drawn));
  s_row = 0U;
}

static void format_display(void)
{
  unsigned mm = (unsigned)((float)s_mileage_counts_x2 * 500.0f / SPD_COUNTS_PER_MPS);
  unsigned mmps = s_result && s_elapsed != 0U
                    ? (unsigned)((uint64_t)mm * 1000U / s_elapsed) : s_live_mmps;
  unsigned base = (unsigned)(fminf(fmaxf(track_speed(), 0.0f), 9.99f) * 100.0f + 0.5f) % 1000U;
  unsigned avoid = (unsigned)(fminf(fmaxf(auto_speed(), 0.0f), 9.99f) * 100.0f + 0.5f) % 1000U;
  unsigned peak_mmps = s_peak_mmps;
  unsigned crosses = s_running || s_result ? track_cross_count() : 0U;
  unsigned n0 = s_running || s_result ? track_recovery_entries(TRK_LOSS_STOP) : 0U;
  unsigned n1 = s_running || s_result ? track_recovery_entries(TRK_LOSS_SPIN) : 0U;
  unsigned n2 = s_running || s_result ? track_recovery_entries(TRK_LOSS_SWAY) : 0U;
  unsigned stage = s_stage < 0 ? 0U : (unsigned)s_stage % 10U;
  snprintf(s_wanted[0], sizeof(s_wanted[0]), "%s", s_status);
  if (s_slot != 0U)
    snprintf(s_wanted[1], sizeof(s_wanted[1]), "%s", s_slot == 1U ? "KEY1 SAFE OFFLINE" : "KEY2 FAST OFFLINE");
  else
    snprintf(s_wanted[1], sizeof(s_wanted[1]), "TUNE K1:%s K2:%s",
             s_saved[0] ? "OK" : "--", s_saved[1] ? "OK" : "--");
  snprintf(s_wanted[2], sizeof(s_wanted[2]), "TIME %lu.%lu S",
           (unsigned long)(s_elapsed / 1000U), (unsigned long)(s_elapsed / 100U % 10U));
  snprintf(s_wanted[3], sizeof(s_wanted[3]), "DIST %u.%02u M", mm / 1000U, mm / 10U % 100U);
  snprintf(s_wanted[4], sizeof(s_wanted[4]), "%s %u.%02u M/S",
           s_result ? "AVG" : "SPD", mmps / 1000U, mmps / 10U % 100U);
  snprintf(s_wanted[5], sizeof(s_wanted[5]), "SET %u.%02u A %u.%02u",
           base / 100U, base % 100U, avoid / 100U, avoid % 100U);
  snprintf(s_wanted[6], sizeof(s_wanted[6]), "MX %u/%u MN MODE %u",
           crosses % 10U, track_cross_stop() % 10U, (unsigned)track_loss_mode() % 10U);
  snprintf(s_wanted[7], sizeof(s_wanted[7]), "MN0 %u MN1 %u MN2 %u",
           n0 % 100U, n1 % 100U, n2 % 100U);
  if (s_result)
    snprintf(s_wanted[8], sizeof(s_wanted[8]), "AVOID %u  PEAK %u.%02u",
             s_stages[1] % 100U, peak_mmps / 1000U % 100U, peak_mmps / 10U % 100U);
  else
    snprintf(s_wanted[8], sizeof(s_wanted[8]), "A%u N%u TOF %u MM",
             stage, s_stages[1] % 100U, auto_threshold() % 10000U);
  snprintf(s_wanted[9], sizeof(s_wanted[9]), "REJOIN %u HANDOFF %u",
           s_stages[7] % 100U, s_stages[9] % 100U);
}

void race_display_tick(void)
{
  if (bsp_millis() - s_refresh >= 200U || s_refresh == 0U) {
    s_refresh = bsp_millis();
    format_display();
    return;
  }
  if (s_row == 0U) {
    unsigned remaining = LCD_LINES;
    while (strcmp(s_wanted[s_line], s_drawn[s_line]) == 0) {
      s_line = (uint8_t)((s_line + 1U) % LCD_LINES);
      if (--remaining == 0U) return;
    }
    memcpy(s_line_text, s_wanted[s_line], sizeof(s_line_text));
  }

  uint8_t pixels[LCD_ROW_PIXELS * 2U] = {0};
  uint16_t color = s_line == 0U ? C_CYAN : C_WHITE;
  for (unsigned col = 0; col < LCD_COLUMNS && s_line_text[col] != '\0'; ++col) {
    unsigned ch = (unsigned char)s_line_text[col];
    if (ch < ' ' || ch > 'Z') continue;
    uint8_t bits = s_font[ch - ' '][s_row / 2U];
    for (unsigned bit = 0; bit < 5U; ++bit) {
      if ((bits & (0x10U >> bit)) != 0U) {
        unsigned offset = col * 24U + bit * 4U;
        pixels[offset] = pixels[offset + 2U] = (uint8_t)(color >> 8);
        pixels[offset + 1U] = pixels[offset + 3U] = (uint8_t)color;
      }
    }
  }
  uint16_t y = (uint16_t)(LCD_TEXT_Y + s_line * LCD_LINE_PITCH + s_row);
  if (!hmi_tft_row(LCD_TEXT_X, y, pixels, LCD_ROW_PIXELS)) return;
  if (++s_row == GLYPH_ROWS) {
    memcpy(s_drawn[s_line], s_line_text, sizeof(s_line_text));
    s_row = 0U;
    s_line = (uint8_t)((s_line + 1U) % LCD_LINES);
  }
}
