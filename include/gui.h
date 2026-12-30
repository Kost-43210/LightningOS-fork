#ifndef _LOS_GUI_H
#define _LOS_GUI_H

/* Enters mode 13h, runs the desktop/window manager loop until the user
   quits it (taskbar "Shell" button or Esc), then restores the 80x25 text
   console the shell was running in. */
void gui_run(void);

#endif
