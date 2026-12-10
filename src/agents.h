/* Pure model for the agent monitor pane: one Agent per coding-agent session (Claude Code,
   OpenCode, Kilo Code), sorting, expiry and text cleanup. No I/O; unit tests in
   tests/test_agents.c (make test). */
#ifndef AGENTS_H
#define AGENTS_H

#include <stddef.h>

#define AGENT_MAX 24
#define AGENT_SAID 3000                 /* bytes kept of the last message */
#define AGENT_RECENT_MS (5 * 60 * 1000) /* how long a closed agent stays listed */
#define AGENT_GUESS_MS (20 * 1000)      /* a tool running this long may be waiting for approval */

typedef enum { AG_CLAUDE, AG_OPENCODE, AG_KILO } AgentKind;

/* In display order. */
typedef enum { AS_NEEDS, AS_BUSY, AS_IDLE, AS_RECENT } AgentState;

typedef struct {
    AgentKind kind;
    AgentState state;
    char id[96];
    char title[128];
    char model[64];
    char activity[256];        /* current or last tool, "Bash: make test" */
    char need[1024];           /* NEEDS: the question, pending command or reason */
    char said[AGENT_SAID];     /* last message, newlines kept */
    int guess;                 /* NEEDS only because a tool has run for a long time */
    long long started_ms, updated_ms, closed_ms; /* epoch milliseconds, 0 = unknown */
    long long ctx_tokens;      /* context size (Claude) */
    long long tokens_in, tokens_out;
    double cost;
    int added, removed;        /* lines changed */
} Agent;

/* A session that was seen open, to tell when it closed. */
typedef struct {
    char id[96];
    int open;
    long long closed_ms;
} AgentSeen;

/* Notes whether session id is open and returns when it closed: 0 while open, now_ms from
   the scan that first finds it closed, updated_ms if it was never seen open. seen[n] starts
   zeroed. */
long long agents_closed_at(AgentSeen *seen, int n, const char *id, int open,
                           long long updated_ms, long long now_ms);

const char *agents_kind_name(AgentKind k);

/* 1 when dir is root or inside it. */
int agents_within(const char *root, const char *dir);

/* By state (NEEDS first), then most recently updated, then id. */
void agents_sort(Agent *a, int n);

/* 1 when a closed agent is older than AGENT_RECENT_MS. */
int agents_expired(const Agent *a, long long now_ms);

/* Copies src as one line: whitespace runs become one space, control bytes are dropped,
   and Markdown "**", "`" and leading "#" are removed. Cuts on a UTF-8 boundary. */
void agents_oneline(char *dst, size_t size, const char *src);

/* agents_oneline without the Markdown removal, for commands and anything else where "**",
   "`" and "#" are part of the text. */
void agents_plain_line(char *dst, size_t size, const char *src);

/* Copies src keeping newlines; tabs become spaces and other control bytes are dropped, so
   text written by an agent cannot send escape sequences to the terminal. */
void agents_clean(char *dst, size_t size, const char *src);

/* "950", "84k", "1.2M". */
void agents_fmt_count(char *dst, size_t size, long long n);

/* "31s", "12m", "3h", "2d". Negative counts as 0. */
void agents_fmt_age(char *dst, size_t size, long long ms);

#endif
