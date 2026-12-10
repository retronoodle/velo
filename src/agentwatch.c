/* Agent discovery for the pane. See agentwatch.h. */
#ifndef _WIN32
    #define _XOPEN_SOURCE 700   /* realpath, kill, clock_gettime under -std=c99 */
#endif
#ifdef __APPLE__
    #define _DARWIN_C_SOURCE
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "agentwatch.h"

#ifdef _WIN32
static Agent none[1];
void agentwatch_set_root(void) {}
void agentwatch_scan(void) {}
const Agent *agentwatch_list(int *n) { *n = 0; return none; }
int agentwatch_sqlite_missing(void) { return 0; }
void agentwatch_reset(void) {}
long long agentwatch_now(void) { return 0; }
#else

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#include "agent_claude.h"
#include "agent_db.h"

#define BASE_LEN 1024               /* a config or data folder */
#define DIR_LEN (BASE_LEN + 320)    /* one or two names below it */
#define PATH_LEN 2048               /* a file below that */
#define MAX_CLAUDE AGENT_MAX
#define MAX_PROCS 32
#define MAX_IDS 128
#define MAX_SEEN (AGENTDB_MAX * 4)
#define PROC_SCAN_MS 5000
#define SMALL_FILE (64 * 1024)
/* OpenCode and Kilo windows are found through /proc, so their sessions are Linux only. */
#ifdef __linux__
    #define DB_SOURCES 1
#else
    #define DB_SOURCES 0
#endif

typedef struct {
    int used, live;
    long long closed_ms;
    ClaudeSession s;
    ClaudeTail t;
    ClaudeFollow f;
    char path[PATH_LEN];    /* transcript, empty until found */
} Claude;

typedef struct {
    long long size, mtime_ns, inode;
} Stamp;

typedef struct {
    AgentKind kind;
    sqlite3 *db;
    Stamp file, wal;
    long long inode;        /* of the file db has open */
    AgentSeen seen[MAX_SEEN];
    int n;
    DbSession rows[AGENTDB_MAX];
} Source;

typedef struct {
    long pid;
    AgentKind kind;
    char cwd[1024];
} Proc;

static char root[BASE_LEN];
static Claude claude[MAX_CLAUDE];
static int seeded;
static Source sources[2] = {{.kind = AG_OPENCODE}, {.kind = AG_KILO}};
static Proc procs[MAX_PROCS];
static int n_procs;
static long long procs_at;
static Agent list[AGENT_MAX];
static int n_list;
static int sqlite_missing;

long long agentwatch_now(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_REALTIME, &ts) != 0) return 0;
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

void agentwatch_set_root(void) {
    char cwd[BASE_LEN];
    if (!getcwd(cwd, sizeof cwd)) return;
    char *real = realpath(cwd, NULL);
    snprintf(root, sizeof root, "%s", real ? real : cwd);
    free(real);
}

const Agent *agentwatch_list(int *n) {
    *n = n_list;
    return list;
}

int agentwatch_sqlite_missing(void) {
    return sqlite_missing;
}

void agentwatch_reset(void) {
    memset(claude, 0, sizeof claude);
    seeded = 0;
    for (int i = 0; i < 2; i++) {
        agentdb_close(sources[i].db);
        AgentKind kind = sources[i].kind;
        memset(&sources[i], 0, sizeof sources[i]);
        sources[i].kind = kind;
    }
    n_procs = 0;
    procs_at = 0;
    n_list = 0;
    sqlite_missing = 0;
}

/* ---- Files ---- */

static int stamp_of(const char *path, Stamp *out) {
    struct stat st;
    if (stat(path, &st) != 0) {
        out->size = out->mtime_ns = out->inode = -1;
        return 0;
    }
#ifdef __APPLE__
    long long ns = (long long)st.st_mtimespec.tv_sec * 1000000000LL + st.st_mtimespec.tv_nsec;
#else
    long long ns = (long long)st.st_mtim.tv_sec * 1000000000LL + st.st_mtim.tv_nsec;
#endif
    out->size = (long long)st.st_size;
    out->mtime_ns = ns;
    out->inode = (long long)st.st_ino;
    return 1;
}

/* A small file as a malloc'd string, or NULL. */
static char *read_small(const char *path) {
    FILE *fp = fopen(path, "rb");
    if (!fp) return NULL;
    char *buf = malloc(SMALL_FILE);
    if (buf) {
        size_t got = fread(buf, 1, SMALL_FILE - 1, fp);
        buf[got] = '\0';
    }
    fclose(fp);
    return buf;
}

/* $var, or $HOME/fallback. */
static void base_dir(char *out, size_t size, const char *var, const char *fallback) {
    const char *v = getenv(var), *home = getenv("HOME");
    if (v && v[0]) snprintf(out, size, "%s", v);
    else snprintf(out, size, "%s/%s", home ? home : "", fallback);
}

static int ends_with(const char *s, const char *suffix) {
    size_t n = strlen(s), m = strlen(suffix);
    return n >= m && strcmp(s + n - m, suffix) == 0;
}

/* ---- Processes ---- */

static int pid_alive(long pid) {
    return pid > 0 && (kill((pid_t)pid, 0) == 0 || errno == EPERM);
}

/* 1 when pid still is the process that started at proc_start (Linux), so a reused pid
   is not mistaken for the agent. */
static int same_process(long pid, const char *proc_start) {
    if (!pid_alive(pid)) return 0;
#ifdef __linux__
    if (!proc_start[0]) return 1;
    char path[64], buf[1024];
    snprintf(path, sizeof path, "/proc/%ld/stat", pid);
    FILE *fp = fopen(path, "r");
    if (!fp) return 1;
    size_t got = fread(buf, 1, sizeof buf - 1, fp);
    fclose(fp);
    buf[got] = '\0';
    char *p = strrchr(buf, ')');              /* the name may contain spaces */
    for (int field = 2; p && field < 22; field++) p = strchr(p + 1, ' ');
    if (!p) return 1;
    return strtoull(p + 1, NULL, 10) == strtoull(proc_start, NULL, 10);
#else
    (void)proc_start;
    return 1;
#endif
}

/* The OpenCode and Kilo windows open in the project, found through /proc. */
static void scan_procs(long long now) {
    if (procs_at && now - procs_at < PROC_SCAN_MS) return;
    procs_at = now;
    n_procs = 0;
    DIR *d = opendir("/proc");
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)) && n_procs < MAX_PROCS) {
        if (!isdigit((unsigned char)e->d_name[0])) continue;
        char path[300], comm[32] = "";
        snprintf(path, sizeof path, "/proc/%s/comm", e->d_name);
        FILE *fp = fopen(path, "r");
        if (!fp) continue;
        if (!fgets(comm, sizeof comm, fp)) comm[0] = '\0';
        fclose(fp);
        AgentKind kind;
        if (strcmp(comm, "opencode\n") == 0) kind = AG_OPENCODE;
        else if (strcmp(comm, ".kilo\n") == 0 || strcmp(comm, "kilo\n") == 0) kind = AG_KILO;
        else continue;

        Proc *p = &procs[n_procs];
        snprintf(path, sizeof path, "/proc/%s/cwd", e->d_name);
        ssize_t len = readlink(path, p->cwd, sizeof p->cwd - 1);
        if (len <= 0) continue;
        p->cwd[len] = '\0';
        if (!agents_within(root, p->cwd)) continue;

        /* OpenCode's background server has the same name but is not a window. */
        char args[512];
        snprintf(path, sizeof path, "/proc/%s/cmdline", e->d_name);
        fp = fopen(path, "rb");
        if (!fp) continue;
        size_t got = fread(args, 1, sizeof args - 1, fp);
        fclose(fp);
        args[got] = '\0';
        int server = 0;
        for (size_t i = 0; i < got; i += strlen(args + i) + 1)
            if (strcmp(args + i, "serve") == 0) server = 1;
        if (server) continue;

        p->pid = strtol(e->d_name, NULL, 10);
        p->kind = kind;
        n_procs++;
    }
    closedir(d);
}

/* ---- Claude Code ---- */

/* Claude's folder name for a project path: everything but letters and digits is "-". */
static void project_name(char *out, size_t size, const char *dir) {
    size_t i = 0;
    for (; dir[i] && i + 1 < size; i++)
        out[i] = isalnum((unsigned char)dir[i]) ? dir[i] : '-';
    out[i] = '\0';
}

/* 1 when the folder name is the project's or one below it. Runs of "-" compare as one,
   since a non-ASCII character may be written as one "-" or several. Loose on purpose: the
   caller checks the real path in the transcript. */
static int project_matches(const char *name, const char *prefix) {
    char last = '\0';
    while (*prefix) {
        if (*name != *prefix) return 0;
        last = *prefix;
        if (last == '-') {
            while (*prefix == '-') prefix++;
            while (*name == '-') name++;
        } else {
            prefix++;
            name++;
        }
    }
    return last == '-' || *name == '\0' || *name == '-';
}

static void find_transcript(Claude *c, const char *base) {
    if (c->path[0]) return;
    char name[1024], path[PATH_LEN];
    project_name(name, sizeof name, c->s.cwd);
    snprintf(path, sizeof path, "%s/projects/%s/%s.jsonl", base, name, c->s.session);
    if (access(path, R_OK) != 0) {
        char projects[BASE_LEN + 32];
        snprintf(projects, sizeof projects, "%s/projects", base);
        DIR *d = opendir(projects);
        if (!d) return;
        struct dirent *e;
        int found = 0;
        while (!found && (e = readdir(d))) {
            if (e->d_name[0] == '.') continue;
            snprintf(path, sizeof path, "%s/%s/%s.jsonl", projects, e->d_name, c->s.session);
            found = access(path, R_OK) == 0;
        }
        closedir(d);
        if (!found) return;
    }
    snprintf(c->path, sizeof c->path, "%s", path);
}

static Claude *claude_slot(const char *session) {
    Claude *spare = NULL;
    for (int i = 0; i < MAX_CLAUDE; i++) {
        if (claude[i].used && strcmp(claude[i].s.session, session) == 0) return &claude[i];
        if (!claude[i].used && !spare) spare = &claude[i];
    }
    if (spare) {
        memset(spare, 0, sizeof *spare);
        spare->used = 1;
        snprintf(spare->s.session, sizeof spare->s.session, "%s", session);
    }
    return spare;
}

/* Sessions that closed shortly before the pane opened: recently written transcripts. */
static void seed_recent(const char *base, long long now) {
    char projects[BASE_LEN + 32], prefix[1024];
    snprintf(projects, sizeof projects, "%s/projects", base);
    project_name(prefix, sizeof prefix, root);
    DIR *d = opendir(projects);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (!project_matches(e->d_name, prefix)) continue;
        char dir[DIR_LEN];
        snprintf(dir, sizeof dir, "%s/%s", projects, e->d_name);
        DIR *sub = opendir(dir);
        if (!sub) continue;
        struct dirent *f;
        while ((f = readdir(sub))) {
            if (!ends_with(f->d_name, ".jsonl")) continue;
            char path[PATH_LEN], id[80];
            snprintf(path, sizeof path, "%s/%s", dir, f->d_name);
            Stamp st;
            if (!stamp_of(path, &st)) continue;
            long long written = st.mtime_ns / 1000000;
            if (now - written > AGENT_RECENT_MS) continue;
            snprintf(id, sizeof id, "%.*s", (int)(strlen(f->d_name) - 6), f->d_name);
            Claude *c = claude_slot(id);
            if (!c || c->live || c->closed_ms) continue;
            snprintf(c->path, sizeof c->path, "%s", path);
            claude_follow(c->path, &c->f, &c->t);
            /* The folder name is ambiguous ("a-b" and "a/b"), so check the real path. */
            if (!agents_within(root, c->t.cwd)) {
                c->used = 0;
                continue;
            }
            snprintf(c->s.cwd, sizeof c->s.cwd, "%s", c->t.cwd);
            c->closed_ms = c->s.status_ms = written;
        }
        closedir(sub);
    }
    closedir(d);
}

static void scan_claude(long long now) {
    char base[BASE_LEN], dir[DIR_LEN];
    base_dir(base, sizeof base, "CLAUDE_CONFIG_DIR", ".claude");
    snprintf(dir, sizeof dir, "%s/sessions", base);

    for (int i = 0; i < MAX_CLAUDE; i++) claude[i].live = 0;
    long live_pids[MAX_CLAUDE];
    int n_live = 0;

    DIR *d = opendir(dir);
    if (d) {
        struct dirent *e;
        while ((e = readdir(d))) {
            if (!ends_with(e->d_name, ".json")) continue;   /* never the .key files */
            char path[PATH_LEN];
            snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
            char *json = read_small(path);
            if (!json) continue;
            ClaudeSession s;
            int ok = claude_parse_session(json, &s);
            free(json);
            if (!ok || !agents_within(root, s.cwd) || !same_process(s.pid, s.proc_start))
                continue;
            Claude *c = claude_slot(s.session);
            if (!c) continue;
            c->s = s;
            c->live = 1;
            c->closed_ms = 0;
            if (n_live < MAX_CLAUDE) live_pids[n_live++] = s.pid;
        }
        closedir(d);
    }

    if (!seeded) {
        seed_recent(base, now);
        seeded = 1;
    }

    for (int i = 0; i < MAX_CLAUDE; i++) {
        Claude *c = &claude[i];
        if (!c->used) continue;
        if (c->live) {
            find_transcript(c, base);
            if (c->path[0]) claude_follow(c->path, &c->f, &c->t);
        } else if (!c->closed_ms) {
            /* Same process, new session (/clear, resume): the old one did not close. */
            for (int k = 0; k < n_live; k++)
                if (live_pids[k] == c->s.pid) c->used = 0;
            c->closed_ms = now;
        }
        if (!c->live && now - c->closed_ms > AGENT_RECENT_MS) c->used = 0;
    }
}

static void claude_agent(const Claude *c, Agent *a) {
    const ClaudeTail *t = &c->t;
    memset(a, 0, sizeof *a);
    a->kind = AG_CLAUDE;
    snprintf(a->id, sizeof a->id, "%s", c->s.session);
    agents_oneline(a->title, sizeof a->title,
                   c->s.name[0] ? c->s.name : t->title[0] ? t->title : t->asked);
    const char *model = strncmp(t->model, "claude-", 7) == 0 ? t->model + 7 : t->model;
    snprintf(a->model, sizeof a->model, "%.*s", (int)sizeof a->model - 1, model);
    snprintf(a->said, sizeof a->said, "%s", t->said);
    a->ctx_tokens = t->ctx;
    a->started_ms = c->s.started_ms;
    a->updated_ms = c->s.status_ms;

    char line[500] = "";
    if (t->tool[0])
        snprintf(line, sizeof line, "%s%s%s", t->tool, t->tool_arg[0] ? ": " : "", t->tool_arg);
    agents_plain_line(a->activity, sizeof a->activity, line);

    if (!c->live) {
        a->state = AS_RECENT;
        a->closed_ms = c->closed_ms;
    } else if (strcmp(c->s.status, "waiting") == 0) {
        a->state = AS_NEEDS;
        if (t->tool_pending && t->question[0])
            snprintf(a->need, sizeof a->need, "%s", t->question);
        else if (strcmp(c->s.waiting, "permission prompt") == 0 && t->tool_pending)
            snprintf(a->need, sizeof a->need, "approve %s", a->activity);
        else
            snprintf(a->need, sizeof a->need, "%s", c->s.waiting);
    } else {
        a->state = strcmp(c->s.status, "idle") == 0 ? AS_IDLE : AS_BUSY;
    }
}

/* ---- OpenCode and Kilo ---- */

/* Rereads a database only when it or its write-ahead log changed. */
static void refresh_source(Source *src, const char *path) {
    Stamp file, wal;
    char walpath[PATH_LEN];
    int exists = stamp_of(path, &file);
    if (src->db && (!exists || file.inode != src->inode)) {
        agentdb_close(src->db);     /* deleted or recreated: the handle is on the old file */
        src->db = NULL;
        src->n = 0;
    }
    if (!exists) {
        src->n = 0;
        return;
    }
    snprintf(walpath, sizeof walpath, "%s-wal", path);
    stamp_of(walpath, &wal);
    if (!sqlitedyn_get()) {
        sqlite_missing = 1;
        return;
    }
    if (src->db && memcmp(&file, &src->file, sizeof file) == 0 &&
        memcmp(&wal, &src->wal, sizeof wal) == 0)
        return;
    if (!src->db) {
        src->db = agentdb_open(path);
        src->inode = file.inode;
    }
    if (!src->db) return;
    DbSession *rows = malloc(AGENTDB_MAX * sizeof *rows);
    if (!rows) return;
    int n = agentdb_sessions(src->db, src->kind, root, rows, AGENTDB_MAX);
    if (n >= 0) {
        memcpy(src->rows, rows, (size_t)n * sizeof *rows);
        src->n = n;
        src->file = file;
        src->wal = wal;
    }
    free(rows);
}

/* Session ids of OpenCode's open tabs. Returns -1 when there is no tab file. */
static int read_tabs(char ids[][96], int max) {
    char state[BASE_LEN], path[PATH_LEN];
    base_dir(state, sizeof state, "XDG_STATE_HOME", ".local/state");
    snprintf(path, sizeof path, "%s/opencode/latest/tui/tabs.json", state);
    char *json = read_small(path);
    if (!json) return -1;
    int n = 0;
    for (const char *p = json; n < max && (p = strstr(p, "\"sessionID\"")); ) {
        p += 11;
        while (*p == ':' || *p == ' ' || *p == '"') p++;
        size_t len = strcspn(p, "\"");
        if (len > 0 && len < 96) {
            memcpy(ids[n], p, len);
            ids[n++][len] = '\0';
        }
    }
    free(json);
    return n;
}

typedef struct {
    char id[96];
    long pid;
} Turn;

/* Kilo's markers for turns in progress: files named "<session>.<pid>". */
static int read_turns(Turn *out, int max) {
    char state[BASE_LEN], path[PATH_LEN];
    base_dir(state, sizeof state, "XDG_STATE_HOME", ".local/state");
    snprintf(path, sizeof path, "%s/kilo/session-turn", state);
    DIR *d = opendir(path);
    if (!d) return 0;
    int n = 0;
    struct dirent *e;
    while (n < max && (e = readdir(d))) {
        const char *dot = strrchr(e->d_name, '.');
        if (!dot || dot == e->d_name || dot - e->d_name >= 96) continue;
        long pid = strtol(dot + 1, NULL, 10);
        if (!pid_alive(pid)) continue;
        snprintf(out[n].id, sizeof out[n].id, "%.*s", (int)(dot - e->d_name), e->d_name);
        out[n++].pid = pid;
    }
    closedir(d);
    return n;
}

static void db_agents(Source *src, long long now) {
    if (!src->n) return;
    int open[AGENTDB_MAX] = {0}, busy[AGENTDB_MAX] = {0};

    if (src->kind == AG_OPENCODE) {
        static char tabs[MAX_IDS][96];
        int n_tabs = read_tabs(tabs, MAX_IDS);
        int windows = 0;
        for (int p = 0; p < n_procs; p++) windows += procs[p].kind == AG_OPENCODE;
        for (int i = 0, used = 0; i < src->n && windows; i++) {
            if (n_tabs < 0) open[i] = used++ < windows;
            for (int t = 0; t < n_tabs; t++)
                if (strcmp(tabs[t], src->rows[i].a.id) == 0) open[i] = 1;
            busy[i] = src->rows[i].turn_busy;
        }
    } else {
        static Turn turns[MAX_IDS];
        int n_turns = read_turns(turns, MAX_IDS);
        for (int i = 0; i < src->n; i++)
            for (int t = 0; t < n_turns; t++)
                if (strcmp(turns[t].id, src->rows[i].a.id) == 0) open[i] = busy[i] = 1;
        /* A window with no turn running shows the newest session of its folder. */
        for (int p = 0; p < n_procs; p++) {
            if (procs[p].kind != AG_KILO) continue;
            int working = 0;
            for (int t = 0; t < n_turns; t++) working |= turns[t].pid == procs[p].pid;
            if (working) continue;
            for (int i = 0; i < src->n; i++) {
                if (!open[i] && strcmp(src->rows[i].dir, procs[p].cwd) == 0) {
                    open[i] = 1;
                    break;
                }
            }
        }
    }

    for (int i = 0; i < src->n && n_list < AGENT_MAX; i++) {
        const DbSession *r = &src->rows[i];
        Agent *a = &list[n_list];
        *a = r->a;
        long long closed = agents_closed_at(src->seen, MAX_SEEN, a->id, open[i],
                                            a->updated_ms, now);
        if (!open[i]) {
            if (now - closed > AGENT_RECENT_MS) continue;
            a->state = AS_RECENT;
            a->closed_ms = closed;
            a->need[0] = '\0';
        } else if (r->asking) {
            a->state = AS_NEEDS;
        } else if (busy[i]) {
            a->state = AS_BUSY;
            if (r->tool_since && now - r->tool_since > AGENT_GUESS_MS) {
                a->state = AS_NEEDS;
                a->guess = 1;
                memcpy(a->need, a->activity, sizeof a->activity);
            }
        } else {
            a->state = AS_IDLE;
        }
        n_list++;
    }
}

void agentwatch_scan(void) {
    if (!root[0]) return;
    long long now = agentwatch_now();

    scan_claude(now);

    sqlite_missing = 0;
    if (DB_SOURCES) {
        char data[BASE_LEN], path[DIR_LEN];
        base_dir(data, sizeof data, "XDG_DATA_HOME", ".local/share");
        snprintf(path, sizeof path, "%s/opencode/opencode.db", data);
        refresh_source(&sources[0], path);
        snprintf(path, sizeof path, "%s/kilo/kilo.db", data);
        refresh_source(&sources[1], path);
        if (sources[0].n || sources[1].n) scan_procs(now);
    }

    n_list = 0;
    for (int i = 0; i < MAX_CLAUDE && n_list < AGENT_MAX; i++)
        if (claude[i].used) claude_agent(&claude[i], &list[n_list++]);
    db_agents(&sources[0], now);
    db_agents(&sources[1], now);
    agents_sort(list, n_list);
}
#endif
