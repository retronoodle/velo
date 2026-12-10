/* Agent monitor pane. See agentpane.h. */
#ifndef _WIN32
    #define _POSIX_C_SOURCE 200809L
#endif

#include <stdio.h>
#include <string.h>

#include "agentpane.h"
#include "agents.h"
#include "agentwatch.h"
#include "aichat.h"
#include "chatmd.h"
#include "editor.h"
#include "gitstat.h"
#include "options.h"
#include "tooluse.h"
#include "ui.h"
#include "utf8.h"
#include "viewer.h"

#define MIN_SCREEN_W 80
#define SCAN_MS 1000
#define SPIN_MS 250
#define DOUBLE_CLICK_MS 400
#define WHEEL_LINES 3
#define LINE_LEN 220        /* the widest card (47 columns) in UTF-8 */
#define CARD_LINES 9
#define MAX_LINES (AGENT_MAX * CARD_LINES + 8)

#define SGR_BOLD "\x1b[1m"

typedef enum { L_TOP, L_BODY, L_BOTTOM, L_PLAIN } LineType;

typedef struct {
    char text[LINE_LEN];
    const char *border, *style; /* SGR for the box and for the text */
    LineType type;
    int card;                   /* index in the agent list, -1 for none */
} PaneLine;

static int is_open = 0, has_focus = 0;
static char sel_id[96];
static int top = 0;
static unsigned long scanned_at, painted_at, clicked_at;
static int clicked = -1;
static PaneLine lines[MAX_LINES];
static int n_lines;

int agentpane_width(void) {
    if (!is_open || screen_w < MIN_SCREEN_W) return 0;
    int w = screen_w / 3;
    if (w < 30) w = 30;
    if (w > 48) w = 48;
    return w;
}

int agentpane_focused(void) {
    return has_focus && agentpane_width() > 0;
}

void agentpane_unfocus(void) {
    has_focus = 0;
}

void agentpane_close(void) {
    if (!is_open) return;
    is_open = has_focus = 0;
    top = 0;
    agentwatch_reset();
}

static void scan(void) {
    agentwatch_scan();
    scanned_at = term_ticks_ms();
}

void agentpane_toggle(void) {
#ifdef _WIN32
    show_message("The agent pane isn't supported on Windows.");
#else
    if (!is_open) {
        aichat_close();
        is_open = has_focus = 1;
        if (!agentpane_width()) show_message("The agent pane needs a window at least 80 columns wide.");
        scan();
    } else if (!has_focus) {
        has_focus = 1;
    } else {
        agentpane_close();
    }
#endif
}

static int selected(const Agent *a, int n) {
    for (int i = 0; i < n; i++)
        if (strcmp(a[i].id, sel_id) == 0) return i;
    return 0;
}

/* ---- Building the lines ---- */

static void add_line(LineType type, int card, const char *border, const char *style,
                     const char *text) {
    if (n_lines >= MAX_LINES) return;
    PaneLine *l = &lines[n_lines++];
    l->type = type;
    l->card = card;
    l->border = border;
    l->style = style;
    snprintf(l->text, sizeof l->text, "%s", text);
}

/* One body line, cut mid-word with "…" when too long: a command is more use cut than
   dropped to the next line. */
static void add_cut(int card, const char *border, const char *style, const char *text, int cw) {
    char row[LINE_LEN];
    int len = (int)strlen(text);
    if (utf8_width(text, len) <= cw)
        snprintf(row, sizeof row, "%s", text);
    else
        snprintf(row, sizeof row, "%.*s\xe2\x80\xa6", utf8_byte_at_col(text, len, cw - 1), text);
    add_line(L_BODY, card, border, style, row);
}

/* Word-wraps text into at most max body lines of cw columns; the last one gets "…" when
   there was more. */
static void add_wrapped(int card, const char *border, const char *style, const char *text,
                        int cw, int max) {
    int len = (int)strlen(text), pos = 0;
    for (int i = 0; i < max && pos < len; i++) {
        int end;
        int next = chatmd_row(text, len, pos, cw, 1, &end);
        char row[LINE_LEN];
        int n = end - pos;
        if (n > LINE_LEN - 4) n = LINE_LEN - 4;
        if (i == max - 1 && next < len) {
            while (n > 0 && utf8_width(text + pos, n) > cw - 1) n = utf8_byte_at_col(text + pos, n, cw - 2);
            snprintf(row, sizeof row, "%.*s\xe2\x80\xa6", n, text + pos);
        } else {
            snprintf(row, sizeof row, "%.*s", n, text + pos);
        }
        add_line(L_BODY, card, border, style, row);
        if (next <= pos) break;
        pos = next;
    }
}

static const char *spinner(void) {
    static const char *const frames[] = {
        "\xe2\xa0\x8b", "\xe2\xa0\x99", "\xe2\xa0\xb9", "\xe2\xa0\xb8", "\xe2\xa0\xbc",
        "\xe2\xa0\xb4", "\xe2\xa0\xa6", "\xe2\xa0\xa7", "\xe2\xa0\x87", "\xe2\xa0\x8f"};
    return frames[(term_ticks_ms() / SPIN_MS) % 10];
}

static void stats_line(const Agent *a, char *out, size_t size) {
    char num[2][16];
    size_t o = 0;
    out[0] = '\0';
#define APPEND(...) \
    do { if (o < size) o += (size_t)snprintf(out + o, size - o, __VA_ARGS__); } while (0)
    if (a->ctx_tokens) {
        agents_fmt_count(num[0], sizeof num[0], a->ctx_tokens);
        APPEND("ctx %s  ", num[0]);
    }
    if (a->tokens_in || a->tokens_out) {
        agents_fmt_count(num[0], sizeof num[0], a->tokens_in);
        agents_fmt_count(num[1], sizeof num[1], a->tokens_out);
        APPEND("%s in %s out  ", num[0], num[1]);
    }
    if (a->cost > 0.0) APPEND("$%.2f  ", a->cost);
    if (a->added || a->removed) APPEND("+%d -%d", a->added, a->removed);
#undef APPEND
}

static void add_card(const Agent *a, int card, int w, long long now) {
    int cw = w - 4;
    char buf[1200], age[16];
    const char *dim = options_chrome_sgr(CH_DIM);

    if (a->state == AS_RECENT) {
        agents_fmt_age(age, sizeof age, now - a->closed_ms);
        snprintf(buf, sizeof buf, "\xe2\x9c\x93 %s \xc2\xb7 %s", agents_kind_name(a->kind),
                 a->title);
        int room = w - (int)strlen(age) - 2;
        int len = utf8_byte_at_col(buf, (int)strlen(buf), room);
        char row[LINE_LEN];
        snprintf(row, sizeof row, "%.*s%*s %s", len, buf,
                 room - utf8_width(buf, len), "", age);
        add_line(L_PLAIN, card, "", dim, row);
        return;
    }

    const char *border = a->state == AS_NEEDS ? options_git_sgr(GK_MODIFIED)
                       : a->state == AS_BUSY  ? options_git_sgr(GK_NEW)
                                              : dim;
    const char *mark = a->state == AS_NEEDS ? "\xe2\x97\x86"
                     : a->state == AS_BUSY  ? spinner()
                                            : "\xe2\x97\x8f";
    snprintf(buf, sizeof buf, "%s %s \xc2\xb7 %s", mark, agents_kind_name(a->kind), a->title);
    add_line(L_TOP, card, border, SGR_BOLD, buf);

    if (a->state == AS_NEEDS) {
        char head[LINE_LEN];
        snprintf(head, sizeof head, "%s",
                 a->guess ? "WAITING ON YOU?" :
                 strncmp(a->need, "approve ", 8) == 0 ? "APPROVE?" : "NEEDS YOU");
        add_line(L_BODY, card, border, border, head);
        agents_plain_line(buf, sizeof buf,
                          strncmp(a->need, "approve ", 8) == 0 ? a->need + 8 : a->need);
        add_wrapped(card, border, "", buf, cw, 4);
    } else {
        if (a->state == AS_BUSY && a->activity[0]) {
            snprintf(buf, sizeof buf, "\xe2\x96\xb8 %s", a->activity);
            add_cut(card, border, "", buf, cw);
        }
        char said[AGENT_SAID];
        agents_oneline(said, sizeof said, a->said);
        if (said[0]) add_wrapped(card, border, dim, said, cw, a->state == AS_BUSY ? 2 : 3);
        else if (a->state == AS_IDLE) add_line(L_BODY, card, border, dim, "no messages yet");
    }

    stats_line(a, buf, sizeof buf);
    if (a->model[0]) add_wrapped(card, border, dim, a->model, cw, 1);
    if (buf[0]) add_wrapped(card, border, dim, buf, cw, 1);

    if (a->started_ms) agents_fmt_age(age, sizeof age, now - a->started_ms);
    else age[0] = '\0';
    add_line(L_BOTTOM, card, border, dim, age);
}

static void build_lines(const Agent *a, int n, int w) {
    n_lines = 0;
    long long now = agentwatch_now();
    int recent_head = 0;
    for (int i = 0; i < n; i++) {
        if (a[i].state == AS_RECENT && !recent_head) {
            add_line(L_PLAIN, -1, "", options_chrome_sgr(CH_DIM),
                     "\xe2\x94\x84 recent \xe2\x94\x84");
            recent_head = 1;
        }
        add_card(&a[i], i, w, now);
    }
    if (!n) {
        add_wrapped(-1, "", "", "No agents in this project.", w - 1, 2);
        add_wrapped(-1, "", options_chrome_sgr(CH_DIM),
                    "Start claude, opencode or kilo in this folder.", w - 1, 3);
    }
    if (agentwatch_sqlite_missing())
        add_wrapped(-1, "", options_git_sgr(GK_MODIFIED), tool_hint(TOOL_SQLITE), w - 1, 4);
    if (!n || agentwatch_sqlite_missing())
        for (int i = 0; i < n_lines; i++)
            if (lines[i].card < 0) lines[i].type = L_PLAIN;
}

/* ---- Drawing ---- */

/* text cut to cols columns, then padded to exactly that. */
static void put_fit(const char *text, int cols) {
    int len = (int)strlen(text);
    if (utf8_width(text, len) > cols) len = utf8_byte_at_col(text, len, cols);
    fb_write(text, len);
    for (int w = utf8_width(text, len); w < cols; w++) fb_write(" ", 1);
}

static void put_rule(int cols) {
    for (int i = 0; i < cols; i++) fb_puts("\xe2\x94\x80");
}

/* A card's top or bottom edge with a label set into it. */
static void put_edge(const PaneLine *l, int w, int highlight) {
    int is_top = l->type == L_TOP;
    int room = w - 5;       /* corners, one rule and a space either side of the label */
    int len = (int)strlen(l->text);
    if (utf8_width(l->text, len) > room) len = utf8_byte_at_col(l->text, len, room);
    int used = len ? utf8_width(l->text, len) + 2 : 0;

    fb_puts(l->border);
    fb_puts(is_top ? "\xe2\x95\xad" : "\xe2\x95\xb0");
    int before = is_top ? 1 : w - 3 - used;
    put_rule(before);
    if (len) {
        fb_puts(options_base_sgr());
        fb_write(" ", 1);
        if (highlight) fb_puts("\x1b[7m");
        fb_puts(l->style);
        fb_write(l->text, len);
        fb_puts(options_base_sgr());
        fb_write(" ", 1);
        fb_puts(l->border);
    }
    put_rule(w - 2 - before - used);
    fb_puts(is_top ? "\xe2\x95\xae" : "\xe2\x95\xaf");
    fb_puts(options_base_sgr());
}

void agentpane_draw(void) {
    int sw = agentpane_width();
    if (!sw) return;
    int x0 = screen_w - sw, w = sw - 1;
    int n;
    const Agent *a = agentwatch_list(&n);
    int sel = selected(a, n);

    int live = 0;
    for (int i = 0; i < n; i++) live += a[i].state != AS_RECENT;
    char head[64];
    snprintf(head, sizeof head, " Agents  %d live", live);
    fb_gotoxy(x0, TEXT_TOP);
    fb_puts(options_chrome_sgr(CH_TAB_BAR));
    put_fit(head, sw);
    fb_puts(options_base_sgr());

    build_lines(a, n, w);

    /* Scroll so the selected card is in view */
    int rows = screen_h - 3 - (TEXT_TOP + 1);
    if (has_focus && n) {
        int first = -1, last = -1;
        for (int i = 0; i < n_lines; i++) {
            if (lines[i].card != sel) continue;
            if (first < 0) first = i;
            last = i;
        }
        if (last >= top + rows) top = last - rows + 1;
        if (first >= 0 && first < top) top = first;
    }
    if (top > n_lines - rows) top = n_lines - rows;
    if (top < 0) top = 0;

    for (int r = 0; r < rows; r++) {
        fb_gotoxy(x0, TEXT_TOP + 1 + r);
        fb_puts(options_base_sgr());
        fb_write(" ", 1);
        if (top + r >= n_lines) {
            put_fit("", w);
            continue;
        }
        const PaneLine *l = &lines[top + r];
        int highlight = has_focus && l->card == sel;
        switch (l->type) {
        case L_TOP:
        case L_BOTTOM:
            put_edge(l, w, highlight && l->type == L_TOP);
            break;
        case L_BODY:
            fb_puts(l->border);
            fb_puts("\xe2\x94\x82 ");
            fb_puts(options_base_sgr());
            fb_puts(l->style);
            put_fit(l->text, w - 4);
            fb_puts(options_base_sgr());
            fb_puts(l->border);
            fb_puts(" \xe2\x94\x82");
            fb_puts(options_base_sgr());
            break;
        default:
            fb_puts(l->style);
            if (highlight) fb_puts("\x1b[7m");   /* after the style, which resets */
            put_fit(l->text, w);
            fb_puts(options_base_sgr());
            break;
        }
    }

    fb_gotoxy(x0, screen_h - 3);
    fb_puts(options_chrome_sgr(CH_DIM));
    put_fit(has_focus ? " Enter details  Esc editor" : " Alt+A to select", sw);
    fb_puts(options_base_sgr());
}

/* Draws just the pane over the current screen, keeping the cursor and colors. A full
   refresh would also blank the message row. */
static void repaint(void) {
    fb_reset();
    fb_puts("\x1b" "7");
    agentpane_draw();
    fb_puts("\x1b" "8");
    fb_flush();
    painted_at = term_ticks_ms();
}

void agentpane_tick(void) {
    if (!agentpane_width() || editor.menu_active) return;
    unsigned long now = term_ticks_ms();
    int due = 0;
    if (now - scanned_at >= SCAN_MS) {
        scan();
        due = 1;
    } else if (now - painted_at >= SPIN_MS) {
        int n;
        const Agent *a = agentwatch_list(&n);
        for (int i = 0; i < n; i++) due |= a[i].state == AS_BUSY;
    }
    if (due) repaint();
}

/* ---- Details, keys, mouse ---- */

static void show_details(const Agent *a) {
    static char text[AGENT_SAID + 2048];
    static const char *const states[] = {"needs you", "busy", "idle", "closed"};
    char stats[200];
    size_t o = 0, size = sizeof text;
#define APPEND(...) \
    do { if (o < size) o += (size_t)snprintf(text + o, size - o, __VA_ARGS__); } while (0)
    APPEND("%s - %s\n", agents_kind_name(a->kind), a->title);
    APPEND("State: %s%s\n", states[a->state], a->guess ? " (a guess: a tool has run for a while)" : "");
    if (a->model[0]) APPEND("Model: %s\n", a->model);
    stats_line(a, stats, sizeof stats);
    if (stats[0]) APPEND("%s\n", stats);
    if (a->state == AS_NEEDS && a->need[0]) APPEND("\nWaiting on:\n%s\n", a->need);
    if (a->activity[0]) APPEND("\nLast tool:\n%s\n", a->activity);
    if (a->said[0]) APPEND("\nLast message:\n%s\n", a->said);
#undef APPEND
    view_text("Agent", text);
}

static void move(int by) {
    int n;
    const Agent *a = agentwatch_list(&n);
    if (!n) return;
    int i = selected(a, n) + by;
    if (i < 0) i = 0;
    if (i >= n) i = n - 1;
    memcpy(sel_id, a[i].id, sizeof sel_id);
}

int agentpane_key(int key) {
    switch (key) {
    case KEY_ALT_A: agentpane_toggle(); return 1;
    case KEY_ESC:   has_focus = 0; return 1;
    case KEY_UP:    move(-1); return 1;
    case KEY_DOWN:  move(1); return 1;
    case KEY_ENTER: {
        int n;
        const Agent *a = agentwatch_list(&n);
        if (n) {
            Agent copy = a[selected(a, n)];
            show_details(&copy);
        }
        return 1;
    }
    /* Editor-only keys must not act on the document while the pane has focus. */
    case KEY_BACKSPACE: case KEY_DELETE: case KEY_TAB: case KEY_INSERT:
    case KEY_LEFT: case KEY_RIGHT:
    case KEY_HOME: case KEY_SHIFT_HOME:
    case KEY_END: case KEY_SHIFT_END:
    case KEY_PGUP: case KEY_SHIFT_PGUP:
    case KEY_PGDN: case KEY_SHIFT_PGDN:
    case KEY_WORD_LEFT: case KEY_SHIFT_WORD_LEFT:
    case KEY_WORD_RIGHT: case KEY_SHIFT_WORD_RIGHT:
    case KEY_DOC_START: case KEY_SHIFT_DOC_START:
    case KEY_DOC_END: case KEY_SHIFT_DOC_END:
    case KEY_CTRL_X: case KEY_CTRL_C: case KEY_CTRL_V: case KEY_CTRL_A: case KEY_CTRL_Y:
    case KEY_SHIFT_UP: case KEY_SHIFT_DOWN: case KEY_SHIFT_LEFT: case KEY_SHIFT_RIGHT:
    case KEY_BLOCK_UP: case KEY_BLOCK_DOWN: case KEY_BLOCK_LEFT: case KEY_BLOCK_RIGHT:
        return 1;
    default:
        return key >= 32 && key < KEY_BASE;   /* no typing into the document */
    }
}

int agentpane_mouse(const MouseEvent *ev) {
    int sw = agentpane_width();
    if (!sw) return 0;
    int in_pane = ev->x >= screen_w - sw && ev->y >= TEXT_TOP && ev->y <= screen_h - 3;
    if (!in_pane) {
        if (ev->kind == MEV_PRESS || ev->kind == MEV_RIGHT_PRESS) has_focus = 0;
        return 0;
    }
    switch (ev->kind) {
    case MEV_WHEEL_UP:
    case MEV_WHEEL_DOWN: {  /* never takes focus: unfocused, it only scrolls */
        int by = ev->kind == MEV_WHEEL_UP ? -1 : 1;
        if (has_focus) move(by);
        else top += by * WHEEL_LINES;      /* agentpane_draw() clamps it */
        return 1;
    }
    case MEV_PRESS:
    case MEV_RIGHT_PRESS: {
        has_focus = 1;
        int line = top + ev->y - (TEXT_TOP + 1);
        int n;
        const Agent *a = agentwatch_list(&n);
        if (ev->y <= TEXT_TOP || line >= n_lines || lines[line].card < 0 || lines[line].card >= n)
            return 1;
        int card = lines[line].card;
        unsigned long now = term_ticks_ms();
        int twice = ev->kind == MEV_PRESS && card == clicked && now - clicked_at < DOUBLE_CLICK_MS;
        memcpy(sel_id, a[card].id, sizeof sel_id);
        clicked = twice ? -1 : card;
        clicked_at = now;
        if (twice) {
            Agent copy = a[card];
            show_details(&copy);
        }
        return 1;
    }
    default:
        return 0;   /* drag/release belong to a selection that started in the editor */
    }
}
