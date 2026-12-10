/* Claude Code reader for the agent pane. See agent_claude.h. The transcript format is
   internal to Claude Code, so anything missing just leaves a field empty. */
#ifndef _WIN32
    #define _POSIX_C_SOURCE 200809L
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "agent_claude.h"
#include "ai.h"

#define MAX_RESULTS 64
#define MAX_BLOCKS 32

/* Copies the string at path into dst (empty when missing). Returns 1 if found. */
static int get_str(const char *json, const char *path, char *dst, size_t size) {
    char *v = ai_json_get_string(json, path);
    if (!v) {
        if (size) dst[0] = '\0';
        return 0;
    }
    agents_clean(dst, size, v);
    free(v);
    return 1;
}

static long long get_num(const char *json, const char *path) {
    char *v = ai_json_get_raw(json, path);
    if (!v) return 0;
    long long n = strtoll(v[0] == '"' ? v + 1 : v, NULL, 10);
    free(v);
    return n;
}

static int get_true(const char *json, const char *path) {
    char *v = ai_json_get_raw(json, path);
    int yes = v && strcmp(v, "true") == 0;
    free(v);
    return yes;
}

int claude_parse_session(const char *json, ClaudeSession *out) {
    memset(out, 0, sizeof *out);
    out->pid = (long)get_num(json, "pid");
    get_str(json, "sessionId", out->session, sizeof out->session);
    get_str(json, "cwd", out->cwd, sizeof out->cwd);
    get_str(json, "name", out->name, sizeof out->name);
    get_str(json, "status", out->status, sizeof out->status);
    get_str(json, "waitingFor", out->waiting, sizeof out->waiting);
    get_str(json, "procStart", out->proc_start, sizeof out->proc_start);
    out->started_ms = get_num(json, "startedAt");
    out->status_ms = get_num(json, "statusUpdatedAt");
    return out->pid > 0 && out->session[0] && out->cwd[0];
}

/* State for one pass, newest line first: the first value found for a field wins. */
typedef struct {
    ClaudeTail found;
    char results[MAX_RESULTS][80]; /* tool_use ids that already have a result */
    int n_results;
} Scan;

static int has_result(const Scan *s, const char *id) {
    for (int i = 0; i < s->n_results; i++)
        if (strcmp(s->results[i], id) == 0) return 1;
    return 0;
}

static void scan_tool_use(Scan *s, const char *line, int block) {
    ClaudeTail *f = &s->found;
    char path[64];
    snprintf(path, sizeof path, "message.content.%d.name", block);
    if (!get_str(line, path, f->tool, sizeof f->tool)) return;
    snprintf(path, sizeof path, "message.content.%d.id", block);
    get_str(line, path, f->tool_id, sizeof f->tool_id);
    f->tool_pending = !has_result(s, f->tool_id);

    static const char *const keys[] = {"command", "file_path", "pattern", "url", "description"};
    for (size_t k = 0; k < sizeof keys / sizeof *keys && !f->tool_arg[0]; k++) {
        snprintf(path, sizeof path, "message.content.%d.input.%s", block, keys[k]);
        get_str(line, path, f->tool_arg, sizeof f->tool_arg);
    }
    if (strcmp(f->tool, "AskUserQuestion") == 0) {
        snprintf(path, sizeof path, "message.content.%d.input.questions.0.question", block);
        get_str(line, path, f->question, sizeof f->question);
    }
}

static void scan_assistant(Scan *s, const char *line) {
    ClaudeTail *f = &s->found;
    char path[64], type[24];

    int blocks = 0;
    for (; blocks < MAX_BLOCKS; blocks++) {
        snprintf(path, sizeof path, "message.content.%d.type", blocks);
        if (!get_str(line, path, type, sizeof type)) break;
    }
    for (int i = blocks - 1; i >= 0; i--) {
        snprintf(path, sizeof path, "message.content.%d.type", i);
        get_str(line, path, type, sizeof type);
        if (strcmp(type, "tool_use") == 0 && !f->tool[0]) {
            scan_tool_use(s, line, i);
        } else if (strcmp(type, "text") == 0 && !f->said[0]) {
            snprintf(path, sizeof path, "message.content.%d.text", i);
            get_str(line, path, f->said, sizeof f->said);
        }
    }
    if (!f->ctx) {
        f->ctx = get_num(line, "message.usage.input_tokens") +
                 get_num(line, "message.usage.cache_read_input_tokens") +
                 get_num(line, "message.usage.cache_creation_input_tokens");
    }
    if (!f->model[0]) get_str(line, "message.model", f->model, sizeof f->model);
}

static void scan_user(Scan *s, const char *line) {
    ClaudeTail *f = &s->found;
    char path[64], text[400];
    for (int i = 0; i < MAX_BLOCKS; i++) {
        snprintf(path, sizeof path, "message.content.%d.tool_use_id", i);
        char id[80];
        if (!get_str(line, path, id, sizeof id)) break;
        if (s->n_results < MAX_RESULTS) snprintf(s->results[s->n_results++], 80, "%s", id);
    }
    /* A plain string is what the user typed; "<...>" wrappers are harness notes. */
    if (!f->asked[0] && !get_true(line, "isMeta") &&
        get_str(line, "message.content", text, sizeof text) && text[0] != '<')
        snprintf(f->asked, sizeof f->asked, "%s", text);
}

static void scan_line(Scan *s, const char *line) {
    /* Cheap substring test first: most lines are bulky records we never need. */
    if (!strstr(line, "\"type\":\"assistant\"") && !strstr(line, "\"type\":\"user\"") &&
        !strstr(line, "\"type\":\"ai-title\""))
        return;
    char type[24];
    if (!get_str(line, "type", type, sizeof type)) return;
    ClaudeTail *f = &s->found;
    if (strcmp(type, "ai-title") == 0) {
        if (!f->title[0]) get_str(line, "aiTitle", f->title, sizeof f->title);
        return;
    }
    int assistant = strcmp(type, "assistant") == 0;
    if (!assistant && strcmp(type, "user") != 0) return;
    if (get_true(line, "isSidechain")) return;
    if (!f->cwd[0]) get_str(line, "cwd", f->cwd, sizeof f->cwd);
    if (assistant) scan_assistant(s, line);
    else scan_user(s, line);
}

#define TAKE(field) \
    do { if (s->found.field[0]) snprintf(t->field, sizeof t->field, "%s", s->found.field); } while (0)

void claude_scan(ClaudeTail *t, char *data, int len) {
    Scan *s = calloc(1, sizeof *s);
    if (!s) return;
    int end = len;
    while (end > 0) {
        if (data[end - 1] == '\n') end--;
        int start = end;
        while (start > 0 && data[start - 1] != '\n') start--;
        if (end > start) {
            char saved = end < len ? data[end] : '\0';
            if (end < len) data[end] = '\0';
            scan_line(s, data + start);
            if (end < len) data[end] = saved;
        }
        end = start;
        const ClaudeTail *f = &s->found;
        if (f->said[0] && f->asked[0] && f->tool[0] && f->ctx && f->title[0]) break;
    }

    TAKE(said);
    TAKE(asked);
    TAKE(title);
    TAKE(cwd);
    TAKE(model);
    if (s->found.ctx) t->ctx = s->found.ctx;
    if (s->found.tool[0]) {
        TAKE(tool);
        memcpy(t->tool_arg, s->found.tool_arg, sizeof t->tool_arg);
        memcpy(t->tool_id, s->found.tool_id, sizeof t->tool_id);
        memcpy(t->question, s->found.question, sizeof t->question);
        t->tool_pending = s->found.tool_pending;
    } else if (t->tool_pending && has_result(s, t->tool_id)) {
        t->tool_pending = 0;   /* the result arrived after the call */
    }
    free(s);
}

#ifdef _WIN32
int claude_follow(const char *path, ClaudeFollow *f, ClaudeTail *t) {
    (void)path; (void)f; (void)t;
    return -1;
}
#else
int claude_follow(const char *path, ClaudeFollow *f, ClaudeTail *t) {
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) return -1;
    long long size = (long long)st.st_size;
    long long mtime = (long long)st.st_mtim.tv_sec * 1000000000LL + st.st_mtim.tv_nsec;
    if (f->seen && size == f->size && mtime == f->mtime_ns) return 0;

    if (size < f->offset) {          /* truncated or replaced: start over */
        f->offset = 0;
        memset(t, 0, sizeof *t);
    }
    long long from = f->offset;
    int cut = 0;                     /* starting in the middle of a line */
    if (size - from > CLAUDE_TAIL_MAX) {
        from = size - CLAUDE_TAIL_MAX;
        cut = 1;
    }
    int want = (int)(size - from);

    FILE *fp = fopen(path, "rb");
    if (!fp) return -1;
    char *buf = malloc((size_t)want + 1);
    if (!buf || fseek(fp, (long)from, SEEK_SET) != 0) {
        free(buf);
        fclose(fp);
        return -1;
    }
    int got = (int)fread(buf, 1, (size_t)want, fp);
    fclose(fp);
    buf[got] = '\0';

    int begin = 0;
    if (cut) {
        while (begin < got && buf[begin] != '\n') begin++;
        if (begin < got) begin++;
    }
    int stop = got;                  /* leave a half-written last line for next time */
    while (stop > begin && buf[stop - 1] != '\n') stop--;

    if (stop > begin) claude_scan(t, buf + begin, stop - begin);
    free(buf);
    if (stop > begin || !cut) f->offset = from + stop;
    else f->offset = size;           /* one line longer than the limit: skip it */
    f->size = size;
    f->mtime_ns = mtime;
    f->seen = 1;
    return 1;
}
#endif
