#ifndef OPENETD_HEARTBEAT_H
#define OPENETD_HEARTBEAT_H

#include "types.h"

void heartbeat_init(void);
void heartbeat_tick(void);
void heartbeat_render_if_due(void);
void heartbeat_render_now(void);
void heartbeat_set_enabled(bool enabled);

#endif
