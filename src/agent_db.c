/* OpenCode and Kilo reader. See agent_db.h. Text columns are cut with substr() so a huge
   tool output is never copied, and every statement is finalized at once so no read lock is
   held while the agent wants to write. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "agent_db.h"

#define TRANSIENT ((void (*)(void *))-1)
#define MESSAGES 6

typedef struct {
    const char *sessions;
    const char *messages;   /* ?1 session: id, role, text */
    const char *parts;      /* ?1 message, ?2 session: type, tool, status, arg, question, text, time */
} Queries;

#define SESSION_COLS \
    "select id, substr(title,1,200), directory, time_created, time_updated, " \
    "coalesce(cost,0), coalesce(tokens_input,0), coalesce(tokens_output,0), " \
    "coalesce(summary_additions,0), coalesce(summary_deletions,0), " \
    "case when json_valid(model) then substr(json_extract(model,'$.id'),1,100) end, "
#define SESSION_WHERE \
    " where parent_id is null and time_archived is null " \
    "and (directory = ?1 or substr(directory, 1, length(?2)) = ?2) " \
    "order by time_updated desc limit 8"

#define PART_ARG \
    "substr(coalesce(json_extract(data,'$.state.input.command'), " \
    "json_extract(data,'$.state.input.filePath'), json_extract(data,'$.state.input.path'), " \
    "json_extract(data,'$.state.input.pattern'), json_extract(data,'$.state.input.url'), " \
    "json_extract(data,'$.state.input.description')),1,300), " \
    "substr(json_extract(data,'$.state.input.questions[0].question'),1,1000), " \
    "substr(json_extract(data,'$.text'),1,3000), time_created "

static const Queries KILO = {
    SESSION_COLS "0, 0 from session" SESSION_WHERE,
    "select id, json_extract(data,'$.role'), null from message "
    "where session_id = ?1 order by time_created desc, id desc limit 6",
    "select json_extract(data,'$.type'), substr(json_extract(data,'$.tool'),1,40), "
    "substr(json_extract(data,'$.state.status'),1,20), " PART_ARG
    "from part where message_id = ?1 and session_id = ?2 order by id desc limit 20",
};

static const Queries OPENCODE = {
    SESSION_COLS "coalesce(time_busy,0), coalesce(time_idle,0) from session_v2" SESSION_WHERE,
    "select id, type, substr(json_extract(data,'$.text'),1,3000) from session_message "
    "where session_id = ?1 and type in ('assistant','user') order by seq desc limit 6",
    "select type, substr(json_extract(data,'$.name'),1,40), "
    "substr(json_extract(data,'$.state.status'),1,20), " PART_ARG
    "from session_part where session_id = ?2 and message_id = ?1 order by ordinal desc limit 20",
};

sqlite3 *agentdb_open(const char *path) {
    const SqliteApi *q = sqlitedyn_get();
    if (!q) return NULL;
    sqlite3 *db = NULL;
    if (q->open_v2(path, &db, SQLD_OPEN_READONLY, NULL) != SQLD_OK) {
        if (db) q->close_v2(db);
        return NULL;
    }
    q->busy_timeout(db, 0);
    return db;
}

void agentdb_close(sqlite3 *db) {
    const SqliteApi *q = sqlitedyn_get();
    if (q && db) q->close_v2(db);
}

static const char *col(const SqliteApi *q, sqlite3_stmt *s, int i) {
    const unsigned char *t = q->column_text(s, i);
    return t ? (const char *)t : "";
}

/* Reads one message's parts, newest first. newest says it is the latest message, the only
   one whose tools can still be running. Returns 0 on a database error. */
static int read_parts(const SqliteApi *q, sqlite3 *db, const Queries *sql, DbSession *d,
                      const char *message, int assistant, int newest, int *have_tool) {
    sqlite3_stmt *s = NULL;
    if (q->prepare_v2(db, sql->parts, -1, &s, NULL) != SQLD_OK) return 0;
    q->bind_text(s, 1, message, -1, TRANSIENT);
    q->bind_text(s, 2, d->a.id, -1, TRANSIENT);
    int rc;
    while ((rc = q->step(s)) == SQLD_ROW) {
        const char *type = col(q, s, 0);
        if (assistant && strcmp(type, "text") == 0 && !d->a.said[0]) {
            agents_clean(d->a.said, sizeof d->a.said, col(q, s, 5));
        } else if (strcmp(type, "tool") == 0) {
            const char *tool = col(q, s, 1);
            int running = newest && strcmp(col(q, s, 2), "running") == 0;
            if (running && strcmp(tool, "question") == 0) {
                d->asking = 1;
                agents_clean(d->a.need, sizeof d->a.need, col(q, s, 4));
            } else if (running && strcmp(tool, "task") != 0) {
                d->tool_since = q->column_int64(s, 6);   /* sub-agents run long on purpose */
            }
            if (!*have_tool) {
                char line[400];
                const char *arg = col(q, s, 3);
                snprintf(line, sizeof line, "%s%s%s", tool, arg[0] ? ": " : "", arg);
                agents_plain_line(d->a.activity, sizeof d->a.activity, line);
                *have_tool = 1;
            }
        }
    }
    q->finalize(s);
    return rc == SQLD_DONE;
}

static int read_messages(const SqliteApi *q, sqlite3 *db, const Queries *sql, DbSession *d) {
    struct { char id[96]; int assistant; } msg[MESSAGES];
    int n = 0, rc;
    sqlite3_stmt *s = NULL;
    if (q->prepare_v2(db, sql->messages, -1, &s, NULL) != SQLD_OK) return 0;
    q->bind_text(s, 1, d->a.id, -1, TRANSIENT);
    while ((rc = q->step(s)) == SQLD_ROW && n < MESSAGES) {
        snprintf(msg[n].id, sizeof msg[n].id, "%s", col(q, s, 0));
        msg[n].assistant = strcmp(col(q, s, 1), "assistant") == 0;
        n++;
    }
    q->finalize(s);
    if (rc != SQLD_DONE && rc != SQLD_ROW) return 0;

    int have_tool = 0;
    for (int i = 0; i < n && !d->a.said[0]; i++) {
        if (!read_parts(q, db, sql, d, msg[i].id, msg[i].assistant, i == 0, &have_tool))
            return 0;
    }
    return 1;
}

int agentdb_sessions(sqlite3 *db, AgentKind kind, const char *root, DbSession *out, int max) {
    const SqliteApi *q = sqlitedyn_get();
    if (!q || !db) return -1;
    const Queries *sql = kind == AG_OPENCODE ? &OPENCODE : &KILO;

    char under[1100];
    size_t len = strlen(root);
    snprintf(under, sizeof under, "%s%s", root, len && root[len - 1] == '/' ? "" : "/");

    sqlite3_stmt *s = NULL;
    if (q->prepare_v2(db, sql->sessions, -1, &s, NULL) != SQLD_OK) return -1;
    q->bind_text(s, 1, root, -1, TRANSIENT);
    q->bind_text(s, 2, under, -1, TRANSIENT);

    int n = 0, rc;
    while ((rc = q->step(s)) == SQLD_ROW && n < max) {
        DbSession *d = &out[n++];
        memset(d, 0, sizeof *d);
        d->a.kind = kind;
        snprintf(d->a.id, sizeof d->a.id, "%s", col(q, s, 0));
        agents_oneline(d->a.title, sizeof d->a.title, col(q, s, 1));
        snprintf(d->dir, sizeof d->dir, "%s", col(q, s, 2));
        d->a.started_ms = q->column_int64(s, 3);
        d->a.updated_ms = q->column_int64(s, 4);
        d->a.cost = q->column_double(s, 5);
        d->a.tokens_in = q->column_int64(s, 6);
        d->a.tokens_out = q->column_int64(s, 7);
        d->a.added = (int)q->column_int64(s, 8);
        d->a.removed = (int)q->column_int64(s, 9);
        agents_oneline(d->a.model, sizeof d->a.model, col(q, s, 10));
        long long busy = q->column_int64(s, 11), idle = q->column_int64(s, 12);
        d->turn_busy = busy > 0 && busy > idle;
    }
    q->finalize(s);
    if (rc != SQLD_DONE && rc != SQLD_ROW) return -1;

    for (int i = 0; i < n; i++)
        if (!read_messages(q, db, sql, &out[i])) return -1;
    return n;
}
