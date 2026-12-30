#ifndef OPENETD_PIT_H
#define OPENETD_PIT_H

#include "types.h"

void pit_init(uint32_t frequency);
uint32_t pit_get_ticks(void);
uint32_t pit_get_hz(void);
void pit_sleep_ticks(uint32_t ticks);

#endif
