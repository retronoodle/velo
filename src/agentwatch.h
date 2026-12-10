/* Finds the coding agents working in velo's startup folder (or below it) by reading the
   files Claude Code, OpenCode and Kilo already write. Nothing is ever written to them, and
   nothing is read unless the agent pane asks. POSIX only; OpenCode and Kilo need Linux. */
#ifndef AGENTWATCH_H
#define AGENTWATCH_H

#include "agents.h"

/* Remembers the folder velo started in (call once at launch). */
void agentwatch_set_root(void);

/* Rebuilds the list. Files that have not changed since the last call are not reread. */
void agentwatch_scan(void);

/* The agents from the last scan, in display order. */
const Agent *agentwatch_list(int *n);

/* 1 when OpenCode or Kilo data exists but SQLite could not be loaded. */
int agentwatch_sqlite_missing(void);

/* Forgets everything and closes the databases (the pane was closed). */
void agentwatch_reset(void);

/* Epoch milliseconds, the clock used by the agents' timestamps. */
long long agentwatch_now(void);

#endif
