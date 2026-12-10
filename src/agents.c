/* Pure model for the agent monitor pane. See agents.h. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "agents.h"

const char *agents_kind_name(AgentKind k) {
    switch (k) {
    case AG_CLAUDE:   return "claude";
    case AG_OPENCODE: return "opencode";
    default:          return "kilo";
    }
}

int agents_within(const char *root, const char *dir) {
    if (!root || !dir || !root[0]) return 0;
    size_t n = strlen(root);
    while (n > 1 && root[n - 1] == '/') n--;
    if (strncmp(root, dir, n) != 0) return 0;
    return dir[n] == '\0' || dir[n] == '/' || (n == 1 && root[0] == '/');
}

static int cmp_agent(const void *pa, const void *pb) {
    const Agent *a = pa, *b = pb;
    if (a->state != b->state) return (int)a->state - (int)b->state;
    if (a->updated_ms != b->updated_ms) return a->updated_ms > b->updated_ms ? -1 : 1;
    return strcmp(a->id, b->id);
}

void agents_sort(Agent *a, int n) {
    if (n > 1) qsort(a, (size_t)n, sizeof *a, cmp_agent);
}

int agents_expired(const Agent *a, long long now_ms) {
    return a->state == AS_RECENT && now_ms - a->closed_ms > AGENT_RECENT_MS;
}

long long agents_closed_at(AgentSeen *seen, int n, const char *id, int open,
                           long long updated_ms, long long now_ms) {
    AgentSeen *e = NULL, *spare = NULL;
    for (int i = 0; i < n && !e; i++) {
        if (strcmp(seen[i].id, id) == 0) e = &seen[i];
        else if (!seen[i].open && (!spare || seen[i].closed_ms < spare->closed_ms))
            spare = &seen[i];
    }
    if (open) {
        if (!e) e = spare;
        if (e) {
            snprintf(e->id, sizeof e->id, "%s", id);
            e->open = 1;
            e->closed_ms = 0;
        }
        return 0;
    }
    if (!e) return updated_ms;      /* never seen open: all we know */
    if (e->open) {
        e->open = 0;
        e->closed_ms = now_ms;
    }
    return e->closed_ms;
}

/* Drops a partial UTF-8 character left at the end by a byte limit. */
static void trim_partial(char *s) {
    size_t n = strlen(s), i = n;
    while (i > 0 && ((unsigned char)s[i - 1] & 0xC0) == 0x80) i--;
    if (i == 0) return;
    unsigned char lead = (unsigned char)s[i - 1];
    size_t need = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 1;
    if (n - (i - 1) < need) s[i - 1] = '\0';
}

/* Control bytes, including the C1 range (U+0080..U+009F) some terminals also obey.
   Returns the bytes to skip at s, 0 when s is printable. */
static int control_len(const unsigned char *s) {
    if (*s < 0x20 || *s == 0x7F) return 1;
    if (*s == 0xC2 && s[1] >= 0x80 && s[1] <= 0x9F) return 2;
    return 0;
}

static void oneline(char *dst, size_t size, const char *src, int markdown) {
    if (!size) return;
    size_t o = 0;
    int space = 0, line_start = 1;
    const unsigned char *s = (const unsigned char *)(src ? src : "");
    while (*s && o + 1 < size) {
        if (*s == '\n' || *s == '\t' || *s == '\r' || *s == ' ') {
            if (*s == '\n') line_start = 1;
            space = o > 0;
            s++;
            continue;
        }
        if (markdown && line_start && *s == '#') { s++; continue; }
        line_start = 0;
        if (markdown && *s == '`') { s++; continue; }
        if (markdown && *s == '*' && s[1] == '*') { s += 2; continue; }
        int skip = control_len(s);
        if (skip) { s += skip; continue; }
        if (space) {
            dst[o++] = ' ';
            space = 0;
            if (o + 1 >= size) break;
        }
        dst[o++] = (char)*s++;
    }
    dst[o] = '\0';
    trim_partial(dst);
}

void agents_oneline(char *dst, size_t size, const char *src) {
    oneline(dst, size, src, 1);
}

void agents_plain_line(char *dst, size_t size, const char *src) {
    oneline(dst, size, src, 0);
}

void agents_clean(char *dst, size_t size, const char *src) {
    if (!size) return;
    size_t o = 0;
    const unsigned char *s = (const unsigned char *)(src ? src : "");
    while (*s && o + 1 < size) {
        if (*s == '\n') { dst[o++] = '\n'; s++; continue; }
        if (*s == '\t') { dst[o++] = ' '; s++; continue; }
        int skip = control_len(s);
        if (skip) { s += skip; continue; }
        dst[o++] = (char)*s++;
    }
    dst[o] = '\0';
    trim_partial(dst);
}

void agents_fmt_count(char *dst, size_t size, long long n) {
    if (n < 1000) snprintf(dst, size, "%lld", n < 0 ? 0 : n);
    else if (n < 1000000) snprintf(dst, size, "%lldk", n / 1000);
    else snprintf(dst, size, "%.1fM", (double)n / 1000000.0);
}

void agents_fmt_age(char *dst, size_t size, long long ms) {
    long long s = ms > 0 ? ms / 1000 : 0;
    if (s < 60) snprintf(dst, size, "%llds", s);
    else if (s < 3600) snprintf(dst, size, "%lldm", s / 60);
    else if (s < 86400) snprintf(dst, size, "%lldh", s / 3600);
    else snprintf(dst, size, "%lldd", s / 86400);
}
