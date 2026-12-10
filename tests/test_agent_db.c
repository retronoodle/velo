/* Unit tests for agent_db.c on made-up databases with the OpenCode and Kilo layouts.
   Skipped when SQLite isn't installed. Build and run with: make test */
#include <stdio.h>
#include <string.h>
#include "agent_db.h"

static int failures = 0;

#define CHECK(cond, name) do { \
    if (cond) printf("ok   %s\n", name); \
    else { printf("FAIL %s\n", name); failures++; } \
} while (0)

#define SESSION_COLS \
    "id text, parent_id text, directory text, title text, time_created int, time_updated int," \
    "time_archived int, cost real, tokens_input int, tokens_output int, summary_additions int," \
    "summary_deletions int, model text"

static const char *kilo_sql =
    "create table session(" SESSION_COLS ");"
    "create table message(id text, session_id text, time_created int, data text);"
    "create table part(id text, message_id text, session_id text, time_created int, data text);"
    "insert into session values('s1',null,'/p/app','Fix wrap',10,200,null,0.42,100,20,5,2,"
    "  '{\"id\":\"vendor/model-1\"}');"
    "insert into session values('child','s1','/p/app','sub',10,300,null,0,0,0,0,0,null);"
    "insert into session values('other',null,'/p/app-old','no',10,300,null,0,0,0,0,0,null);"
    "insert into session values('sub',null,'/p/app/src','In a subfolder',10,100,null,0,0,0,0,0,'x');"
    "insert into message values('m1','s1',1,'{\"role\":\"user\"}');"
    "insert into message values('m2','s1',2,'{\"role\":\"assistant\"}');"
    "insert into part values('p1','m1','s1',1,'{\"type\":\"text\",\"text\":\"do it\"}');"
    "insert into part values('p2','m2','s1',2,'{\"type\":\"text\",\"text\":\"On it.\"}');"
    "insert into part values('p3','m2','s1',3,'{\"type\":\"tool\",\"tool\":\"question\","
    "  \"state\":{\"status\":\"running\",\"input\":{\"questions\":[{\"question\":\"Which?\"}]}}}');";

static const char *opencode_sql =
    "create table session_v2(" SESSION_COLS ", time_busy int, time_idle int);"
    "create table session_message(id text, session_id text, type text, seq int, data text);"
    "create table session_part(message_id text, session_id text, ordinal int, type text, time_created int, data text);"
    "insert into session_v2 values('s1',null,'/p/app','Run it',10,200,null,0,30,4,0,0,null,150,null);"
    "insert into session_message values('m1','s1','assistant',1,'{}');"
    "insert into session_message values('m2','s1','idle',2,'{}');"
    "insert into session_part values('m1','s1',0,'text',100,'{\"type\":\"text\",\"text\":\"Running.\"}');"
    "insert into session_part values('m1','s1',1,'tool',100,'{\"type\":\"tool\",\"name\":\"shell\","
    "  \"state\":{\"status\":\"running\",\"input\":{\"command\":\"make\"}}}');";

static int make_db(const char *path, const char *sql) {
    const SqliteApi *q = sqlitedyn_get();
    sqlite3 *db = NULL;
    remove(path);
    if (q->open_v2(path, &db, SQLD_OPEN_READWRITE | SQLD_OPEN_CREATE, NULL) != SQLD_OK) return 0;
    int ok = q->exec(db, sql, NULL, NULL, NULL) == SQLD_OK;
    q->close_v2(db);
    return ok;
}

int main(void) {
    if (!sqlitedyn_get()) {
        printf("skip agent_db: SQLite is not installed\n");
        return 0;
    }
    static DbSession s[AGENTDB_MAX];
    const char *path = "test_agent_db.tmp";

    CHECK(make_db(path, kilo_sql), "kilo: fixture");
    sqlite3 *db = agentdb_open(path);
    int n = agentdb_sessions(db, AG_KILO, "/p/app", s, AGENTDB_MAX);
    CHECK(n == 2, "kilo: project sessions only, no children");
    CHECK(strcmp(s[0].a.id, "s1") == 0 && strcmp(s[1].a.id, "sub") == 0, "kilo: newest first");
    CHECK(strcmp(s[0].a.model, "vendor/model-1") == 0 && !s[1].a.model[0], "kilo: model");
    CHECK(s[0].a.tokens_in == 100 && s[0].a.added == 5 && s[0].a.removed == 2, "kilo: stats");
    CHECK(strcmp(s[0].a.said, "On it.") == 0, "kilo: last reply, not the prompt");
    CHECK(s[0].asking && strcmp(s[0].a.need, "Which?") == 0, "kilo: waiting question");
    CHECK(!s[0].tool_since, "kilo: a question is not a slow tool");
    CHECK(agentdb_sessions(db, AG_OPENCODE, "/p/app", s, AGENTDB_MAX) == -1,
          "other layout is reported, not fatal");
    agentdb_close(db);

    CHECK(make_db(path, opencode_sql), "opencode: fixture");
    db = agentdb_open(path);
    n = agentdb_sessions(db, AG_OPENCODE, "/p/app", s, AGENTDB_MAX);
    CHECK(n == 1 && s[0].turn_busy, "opencode: busy");
    CHECK(!s[0].asking && s[0].tool_since == 100 && strcmp(s[0].a.said, "Running.") == 0,
          "opencode: reply");
    CHECK(strcmp(s[0].a.activity, "shell: make") == 0, "opencode: tool and command");
    agentdb_close(db);

    remove(path);
    if (failures) printf("%d test(s) failed\n", failures);
    return failures ? 1 : 0;
}
