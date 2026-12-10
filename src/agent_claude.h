/* Claude Code reader for the agent pane: parsers for ~/.claude/sessions/<pid>.json and the
   session transcript (.jsonl), and an incremental reader that never loads a whole transcript.
   Unit tests in tests/test_agent_claude.c (make test). */
#ifndef AGENT_CLAUDE_H
#define AGENT_CLAUDE_H

#include "agents.h"

#define CLAUDE_TAIL_MAX (256 * 1024) /* most bytes read from a transcript in one go */

typedef struct {
    long pid;
    char session[80];
    char cwd[1024];
    char name[128];
    char status[24];        /* "busy", "idle", "waiting" */
    char waiting[64];       /* waitingFor: "permission prompt", "input needed" */
    char proc_start[32];    /* process start time, guards against a reused pid */
    long long started_ms, status_ms;
} ClaudeSession;

/* Fills out from a session file's JSON. Returns 0 when pid, sessionId or cwd is missing. */
int claude_parse_session(const char *json, ClaudeSession *out);

/* What the newest part of a transcript says. Zero it before first use. */
typedef struct {
    char said[AGENT_SAID];  /* last assistant text */
    char asked[400];        /* last thing the user typed */
    char title[128];        /* AI-generated session title */
    char cwd[1024];
    char model[64];
    char tool[64];          /* last tool called */
    char tool_arg[400];     /* its command, file or pattern */
    char tool_id[80];
    int tool_pending;       /* no result for it yet */
    char question[1000];    /* AskUserQuestion text, when that is the last tool */
    long long ctx;          /* context tokens of the last reply */
} ClaudeTail;

/* Merges a block of complete transcript lines, newer than anything already in t.
   Lines are read newest first. data is modified (newlines become NULs). */
void claude_scan(ClaudeTail *t, char *data, int len);

typedef struct {
    long long offset;       /* bytes consumed, always at a line boundary */
    long long size, mtime_ns;
    int seen;
} ClaudeFollow;

/* Reads what was appended to path since the last call (at most the last CLAUDE_TAIL_MAX
   bytes) into t. Returns 1 when t was updated, 0 when nothing changed, -1 on error. */
int claude_follow(const char *path, ClaudeFollow *f, ClaudeTail *t);

#endif
