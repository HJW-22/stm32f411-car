#ifndef RACE_H
#define RACE_H

#include <stdint.h>

typedef enum {
  RACE_STOP_NONE,
  RACE_STOP_FINISH,
  RACE_STOP_SERIAL_X,
  RACE_STOP_WIFI_X,
  RACE_STOP_WATCHDOG,
  RACE_STOP_TCP,
  RACE_STOP_WALL,
  RACE_STOP_STALL,
  RACE_STOP_LINE_WHITE,
  RACE_STOP_LINE_IMU,
  RACE_STOP_SWAY_TIMEOUT,
  RACE_STOP_SWAY_DISTANCE,
  RACE_STOP_SWAY_ANGLE,
  RACE_STOP_LINE_TIMEOUT,
  RACE_STOP_RELOST,
  RACE_STOP_SPIN_ANGLE,
  RACE_STOP_AVOID_IMU,
  RACE_STOP_AVOID_TURN,
  RACE_STOP_AVOID_CLEARANCE,
  RACE_STOP_AVOID_DISTANCE,
  RACE_STOP_AVOID_SEARCH,
  RACE_STOP_AVOID_LINE_OFF,
  RACE_STOP_AVOID_REPEAT,
  RACE_STOP_TRACK_COMMAND,
  RACE_STOP_AVOID_COMMAND,
  RACE_STOP_SPEED_COMMAND,
  RACE_STOP_SWEEP_END,
  RACE_STOP_UNKNOWN
} race_stop_reason_t;

void race_init(void);
void race_note_stop(race_stop_reason_t reason);
void race_tick(void);
void race_display_tick(void);
void race_key(uint8_t key);
uint8_t race_local(void);
uint8_t race_allow_serial(const char *line);
void race_odom_reset(void);
void race_profile_command(char sub, uint8_t slot, long angle_deg);
void race_display_invalidate(void);

#endif
