#ifndef _LOS_MOUSE_H
#define _LOS_MOUSE_H

#include "types.h"

void mouse_init(void);

/* 0 if no wheel was detected, 3 for a standard IntelliMouse. */
int  mouse_device_id(void);
bool mouse_present(void);

/* Absolute cursor position, clamped to a caller-supplied screen size, plus
   the current button state. Tracked unconditionally by the IRQ handler so
   the GUI can just poll it. */
void mouse_get_state(int *x, int *y, bool *left, bool *right);
void mouse_set_position(int x, int y);
void mouse_set_bounds(int w, int h);

#endif
