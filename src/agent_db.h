/* OpenCode and Kilo reader for the agent pane: read-only queries on their SQLite databases.
   Unit tests in tests/test_agent_db.c (make test). */
#ifndef AGENT_DB_H
#define AGENT_DB_H

#include "agents.h"
#include "sqlitedyn.h"

#define AGENTDB_MAX 8   /* newest sessions of the project that are looked at */

typedef struct {
    Agent a;                /* a.state is left for the caller, which knows what is running */
    char dir[1024];
    int turn_busy;          /* OpenCode: a turn is in progress */
    int asking;             /* its question tool is waiting for an answer */
    long long tool_since;   /* when the tool that is still running started, 0 = none */
} DbSession;

/* Opens a database read-only without waiting on locks. NULL on failure or without SQLite. */
sqlite3 *agentdb_open(const char *path);
void agentdb_close(sqlite3 *db);

/* Fills out with up to max top-level sessions whose folder is root or inside it, newest
   first. kind is AG_OPENCODE or AG_KILO. Returns the count, or -1 when the database is busy
   or has a different layout (keep what you had). */
int agentdb_sessions(sqlite3 *db, AgentKind kind, const char *root, DbSession *out, int max);

#endif
