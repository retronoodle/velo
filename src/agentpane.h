/* Agent monitor pane (Alt+A, Edit > Agents): cards for the coding agents working in this
   project, in the same right-hand slot as the AI chat. Reads nothing while closed. */
#ifndef AGENTPANE_H
#define AGENTPANE_H

#include "term.h"

/* Columns the pane takes: 0 when closed or the window is narrower than 80 columns. */
int agentpane_width(void);

int agentpane_focused(void);

/* Takes the keyboard away (the file tree took it). */
void agentpane_unfocus(void);

/* Closes the pane and stops all reading (the AI chat is taking the slot). */
void agentpane_close(void);

/* Alt+A / Edit > Agents: opens and focuses; when open, focuses it or (if focused) closes it. */
void agentpane_toggle(void);

/* Draws the pane into the frame buffer. */
void agentpane_draw(void);

/* Call on every idle pass of the main loop. Rescans about once a second and animates the
   spinner, repainting only the pane. Does nothing while the pane is closed. */
void agentpane_tick(void);

/* Handles a key while focused. Returns 1 if consumed; 0 lets the editor handle it. */
int agentpane_key(int key);

/* Mouse: click selects, double-click shows details, the wheel moves the selection.
   Returns 1 if the event was consumed. */
int agentpane_mouse(const MouseEvent *ev);

#endif
