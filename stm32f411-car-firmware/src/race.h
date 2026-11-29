#ifndef RACE_H
#define RACE_H

#include <stdint.h>

void race_init(void);
void race_tick(void);
void race_display_tick(void);
void race_key(uint8_t key);
uint8_t race_local(void);
uint8_t race_allow_serial(const char *line);
void race_odom_reset(void);
void race_profile_command(char sub, uint8_t slot, long angle_deg);
void race_display_invalidate(void);

#endif
