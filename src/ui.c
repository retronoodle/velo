/* Screen drawing: status line, menus, editor area, messages and help. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
    #include <windows.h>
#else
    #include <unistd.h>
#endif

#include "editor.h"
#include "term.h"
#include "clipboard.h"
#include "clipcodec.h"
#include "utf8.h"
#include "menu.h"
#include "options.h"
#include "syntax.h"
#include "buffer.h"
#include "brace.h"
#include "tabs.h"
#include "gitinfo.h"
#include "ui.h"
#include "aicomplete.h"
#include "agentpane.h"
#include "aichat.h"
#include "sidebar.h"

/* Separator between status parts: a thin box-drawing bar (UTF-8, one cell). */
#define STATUS_SEP " \xe2\x94\x82 "

/* Appends a separator and part to out (the first part gets no separator).
   Returns the byte offset where the part starts. */
static size_t add_status_part(char *out, size_t size, const char *part) {
    if (out[0]) strncat(out, STATUS_SEP, size - strlen(out) - 1);
    size_t at = strlen(out);
    strncat(out, part, size - strlen(out) - 1);
    return at;
}

/* Left side of the status line. Level 0 has every part; higher levels drop
   the directory, then the branch, then the F1 hint. branch_at gets the byte
   offset of the branch text, or -1 if it is not shown. */
static void build_status_left(char *out, size_t size, int level, const char *pos,
                              const GitInfo *gi, int *branch_at) {
    out[0] = '\0';
    *branch_at = -1;
    if (level < 3) add_status_part(out, size, "F1=Help");
    add_status_part(out, size, pos);
    if (level < 2 && gi->branch[0]) *branch_at = (int)add_status_part(out, size, gi->branch);
    if (level < 1 && gi->dir[0]) add_status_part(out, size, gi->dir);
}

void draw_status_line() {
    char pos[64];
    Line *cur = &editor.lines[editor.cursor_y];
    snprintf(pos, sizeof(pos), "Line:%d Col:%d %s %s",
             editor.cursor_y + 1,
             utf8_col(cur->text, cur->len, editor.cursor_x) + 1,
             editor.insert_mode ? "INS" : "OVR",
             editor.modified ? "*" : "");

    int fname_only_len = (int)strlen(editor.filename);
    int fname_len_with_space = fname_only_len + 1;
    if (fname_len_with_space > screen_w) fname_len_with_space = screen_w;
    int start = screen_w - fname_len_with_space;
    if (start < 0) start = 0;

    /* Pick the fullest left side that fits before the filename (in cells). */
    const GitInfo *gi = gitinfo_get();
    char left[GIT_DIR_MAX + 256];
    int branch_at = -1;
    for (int level = 0; level < 4; level++) {
        build_status_left(left, sizeof(left), level, pos, gi, &branch_at);
        if (utf8_width(left, (int)strlen(left)) <= start) break;
    }

    int left_len = (int)strlen(left);
    if (left_len > start) left_len = start;   /* only ASCII is cut here (the lowest level) */
    int cells = utf8_width(left, left_len);

    const char *base = options_chrome_sgr(CH_STATUS);
    fb_gotoxy(0, screen_h - 1);
    fb_puts(base);

    /* Left side, with the branch in its own color */
    int bl = branch_at >= 0 ? (int)strlen(gi->branch) : 0;
    if (branch_at >= 0 && branch_at + bl <= left_len) {
        fb_write(left, branch_at);
        fb_puts(options_chrome_sgr(CH_BRANCH));
        fb_write(left + branch_at, bl);
        fb_puts(base);
        fb_write(left + branch_at + bl, left_len - branch_at - bl);
    } else {
        fb_write(left, left_len);
    }
    for (; cells < start; cells++) fb_write(" ", 1);

    /* Filename, bold, after one space */
    int written = start;
    if (start < screen_w) {
        fb_write(" ", 1);
        int copy = screen_w - start - 1;
        if (copy > fname_only_len) copy = fname_only_len;
        fb_puts("\x1b[1m");
        fb_write(editor.filename, copy);
        fb_puts(base);
        written = start + 1 + copy;
    }
    for (; written < screen_w; written++) fb_write(" ", 1);
}

void draw_menu_bar() {
    const char *bar = options_chrome_sgr(CH_BAR);
    fb_gotoxy(0, 0);

    // Fill the bar with the chrome color
    char blank[screen_w];
    memset(blank, ' ', screen_w);
    fb_puts(bar);
    fb_write(blank, screen_w);

    // Draw each menu title; the open one uses its own color, the first letter is bold
    for (int i = 0; i < MENU_COUNT; i++) {
        fb_gotoxy(menus[i].x, 0);
        const char *sgr = (editor.menu_active && editor.selected_menu == i)
                              ? options_chrome_sgr(CH_BAR_SEL) : bar;
        fb_puts(sgr);
        fb_puts("\x1b[1m");
        fb_write(menus[i].title, 1);
        fb_puts(sgr);
        fb_puts(menus[i].title + 1);
    }

    // "VELO" on the right side
    fb_gotoxy(screen_w - 4, 0);
    fb_puts(options_chrome_sgr(CH_BAR_SEL));
    fb_puts("VELO");
    fb_puts(options_base_sgr());
}

/* Item text: the fixed label, or the live value for Options items. */
static const char *item_label(const MenuItem *it, char *buf, int size) {
    if (!it->dynamic) return it->label;
    if (it->action == ACT_LANGUAGE) {
        SynLang auto_lang = syntax_lang_for(editor.filename);
        if (editor.syn_override == 0)
            snprintf(buf, size, "Language: Auto (%s)", syntax_lang_name(auto_lang));
        else
            snprintf(buf, size, "Language: %s", syntax_lang_name((SynLang)(editor.syn_override - 1)));
        return buf;
    }
    options_label(it->action, buf, size);
    return buf;
}

/* Column widths fit the longest label and hint in one menu. */
static void dropdown_widths(int which, int *label_w, int *hint_w) {
    const Menu *m = &menus[which];
    char buf[64];
    *label_w = 0;
    *hint_w = 0;
    for (int i = 0; i < m->count; i++) {
        int l = (int)strlen(item_label(&m->items[i], buf, sizeof(buf)));
        int h = (int)strlen(m->items[i].hint);
        if (l > *label_w) *label_w = l;
        if (h > *hint_w) *hint_w = h;
    }
}

/* Outer box: row 1 is the top border, items are on rows 2.., the bottom border follows. */
void dropdown_rect(int which, int *x, int *w) {
    int label_w, hint_w;
    dropdown_widths(which, &label_w, &hint_w);
    *w = 1 + label_w + 2 + hint_w + 1 + 2;   /* inner text plus the two side borders */
    *x = menus[which].x;
    if (*x + *w > screen_w) *x = screen_w - *w;
}

void draw_dropdown() {
    if (!editor.dropdown_open) return;

    const Menu *m = &menus[editor.selected_menu];
    char buf[64];
    int label_w, hint_w, x, width;
    dropdown_widths(editor.selected_menu, &label_w, &hint_w);
    dropdown_rect(editor.selected_menu, &x, &width);
    const char *base = options_base_sgr();
    const char *dim = options_chrome_sgr(CH_DIM);
    const char *sel = options_chrome_sgr(CH_DROP_SEL);

    /* Top border */
    fb_gotoxy(x, 1);
    fb_puts(dim);
    fb_puts("\xe2\x94\x8c");                         /* top-left corner */
    for (int k = 0; k < width - 2; k++) fb_puts("\xe2\x94\x80");   /* horizontal line */
    fb_puts("\xe2\x94\x90");                         /* top-right corner */
    fb_puts(base);

    for (int i = 0; i < m->count; i++) {
        const char *label = item_label(&m->items[i], buf, sizeof(buf));
        int hl = (i == editor.selected_item);
        fb_gotoxy(x, 2 + i);

        fb_puts(dim);
        fb_puts("\xe2\x94\x82");                     /* left side */
        fb_puts(hl ? sel : base);
        fb_printf(" %-*s  ", label_w, label);
        fb_puts(hl ? sel : dim);
        fb_printf("%-*s", hint_w, m->items[i].hint);
        fb_puts(hl ? sel : base);
        fb_puts(" ");
        fb_puts(dim);
        fb_puts("\xe2\x94\x82");                     /* right side */
        fb_puts(base);
    }

    /* Bottom border */
    fb_gotoxy(x, 2 + m->count);
    fb_puts(dim);
    fb_puts("\xe2\x94\x94");                         /* bottom-left corner */
    for (int k = 0; k < width - 2; k++) fb_puts("\xe2\x94\x80");
    fb_puts("\xe2\x94\x98");                         /* bottom-right corner */
    fb_puts(base);
}

/* Width of the line-number gutter: digits for the last line number (at least 3),
   one space, then a separator bar. 0 when line numbers are off. */
int gutter_w(void) {
    if (!options.line_numbers) return 0;
    int digits = 1, n = editor.line_count;
    while (n >= 10) { digits++; n /= 10; }
    if (digits < 3) digits = 3;   /* keeps the gutter from jumping on short files */
    return digits + 2;
}

int text_x0(void) {
    return sidebar_width();
}

int text_w(void) {
    return screen_w - sidebar_width() - gutter_w() - aichat_width() - agentpane_width();
}

/* Draws one screen row of a file line. scroll_x and column positions are in
   display columns; each character is drawn whole, so wide characters take
   two cells and never split. Tabs fill to the next tab stop, C0 controls show as ^X,
   and invalid bytes show as '?'.
   The line number (if shown) sits in the gutter and is not part of the text. */
/* Per-byte token kinds for the line being drawn. Grown on demand; NULL if out of memory. */
static unsigned char *kind_buf = NULL;
static int kind_cap = 0;

/* 1 while drawing a block selection: draw_row then reads sx1/sx2 as display columns. Set per redraw. */
static int draw_block = 0;

/* Matching-bracket pair to highlight this redraw (byte positions); -1 = none. Set in draw_editor_area. */
static int brace_y1 = -1, brace_x1 = -1, brace_y2 = -1, brace_x2 = -1;

static int brace_marked(int y, int x) {
    return (y == brace_y1 && x == brace_x1) || (y == brace_y2 && x == brace_x2);
}

static unsigned char *kind_buffer(int n) {
    if (n > kind_cap) {
        unsigned char *p = realloc(kind_buf, (size_t)n * 2);
        if (!p) return NULL;
        kind_buf = p;
        kind_cap = n * 2;
    }
    return kind_buf;
}

/* Draws one screen row: bytes [from, to) of file line `file_line`, starting at display
   column col0. `scroll` is the display column at the left edge of the text area (the
   horizontal scroll, or the start column of a wrapped row). kinds (may be NULL) gives
   the token kind of each byte. Selection (reverse video) wins over token colors.
   show_num = 0 leaves the gutter number blank (continuation rows of a wrapped line). */
static void draw_row(int file_line, int show_num, int from, int to, int col0, int scroll,
                     const unsigned char *kinds, int has_sel, int sy1, int sx1, int sy2, int sx2) {
    int hl = 0;      /* 1 while drawing reverse video */
    int cur_kind = TK_PLAIN;   /* token color currently set (when not reversed) */
    int out = 0;     /* text cells emitted so far */
    int gw = gutter_w();
    int tw = text_w();

    if (gw) {
        fb_puts(options_chrome_sgr(CH_DIM));
        if (show_num && file_line < editor.line_count) fb_printf("%*d ", gw - 2, file_line + 1);
        else fb_printf("%*s ", gw - 2, "");
        fb_puts("\xe2\x94\x82");                    /* separator bar */
        fb_puts(options_base_sgr());
    }

    if (file_line < editor.line_count) {
        const Line *ln = &editor.lines[file_line];
        int pos = from, col = col0;
        int right = scroll + tw;
        if (col > scroll) out = col - scroll;

        while (pos < to && col < right) {
            int nxt = utf8_next(ln->text, ln->len, pos);
            int cp;
            utf8_decode(ln->text + pos, ln->len - pos, &cp);
            int w = utf8_cell_w(cp, col);

            int start = col > scroll ? col : scroll;
            int end = col + w < right ? col + w : right;
            if (end > start) {
                int selected = 0;
                if (has_sel && file_line >= sy1 && file_line <= sy2) {
                    if (draw_block) {
                        /* sx1/sx2 are display columns here: selected if the character starts in [sx1, sx2) */
                        selected = col >= sx1 && col < sx2;
                    } else {
                        int from = (file_line == sy1) ? sx1 : 0;
                        int to = (file_line == sy2) ? sx2 : ln->len;
                        selected = pos >= from && pos < to;
                    }
                }
                int kind = kinds ? kinds[pos] : TK_PLAIN;
                /* 0 plain, 2 selected (reverse), 3 matching bracket (bold underline) */
                int mark = !selected && brace_marked(file_line, pos);
                int want = selected ? 2 : mark ? 3 : 0;
                if (want != hl || (want == 0 && kind != cur_kind)) {
                    if (selected) fb_puts("\x1b[7m");
                    else if (mark) { fb_puts(options_base_sgr()); fb_puts("\x1b[1;4m"); }
                    else fb_puts(kind == TK_PLAIN ? options_base_sgr() : syntax_sgr(kind, options.scheme));
                    hl = want;
                    cur_kind = kind;
                }
                while (out < start - scroll) { fb_write(" ", 1); out++; }

                int fully_visible = col >= scroll && col + w <= right;
                if (!fully_visible) {
                    for (int k = start; k < end; k++) fb_write(" ", 1);   /* wide char cut at an edge */
                } else if (cp == '\t') {
                    for (int k = start; k < end; k++) fb_write(" ", 1);
                } else if (utf8_is_c0_ctrl(cp)) {
                    char lab[2];
                    utf8_ctrl_label(cp, lab);
                    fb_write(lab, 2);
                } else if (cp < 0 || (cp >= 0x7F && cp < 0xA0)) {
                    fb_write("?", 1);
                } else {
                    fb_write(ln->text + pos, nxt - pos);   /* includes any combining marks */
                }
                out = end - scroll;
            }
            col += w;
            pos = nxt;
        }
    }

    if (hl || cur_kind != TK_PLAIN) fb_puts(options_base_sgr());
    while (out < tw) { fb_write(" ", 1); out++; }
}

/* Tab bar on row TAB_ROW: the active tab in reverse video. */
static void draw_tab_bar(void) {
    int first, end, x = 0;
    char label[64];
    tab_bar_range(&first, &end);

    const char *bar = options_chrome_sgr(CH_TAB_BAR);
    fb_gotoxy(0, TAB_ROW);
    fb_puts(bar);
    for (int i = first; i < end; i++) {
        int n = tab_bar_label(i, label, sizeof(label));
        int w = utf8_width(label, n);
        if (x + w > screen_w) break;
        int active = (i == tab_current());
        const char *sgr = active ? options_chrome_sgr(CH_TAB_ACT) : bar;
        fb_puts(sgr);
        /* Label is " name[*]" + TAB_TAIL (" │× "): the name, then the divider and close button, dimmed */
        int tail = (int)strlen(TAB_TAIL);
        int name_n = n - tail;
        int marked = name_n >= 2 && label[name_n - 1] == '*';
        fb_write(label, marked ? name_n - 1 : name_n);
        if (marked) {
            fb_puts(options_chrome_sgr(CH_WARN));
            fb_write(label + name_n - 1, 1);
            fb_puts(sgr);
        }
        fb_write(label + name_n, 1);          /* space */
        fb_puts("\x1b[2m");                   /* dim the divider */
        fb_write(label + name_n + 1, 3);      /* │ */
        fb_puts(sgr);
        fb_write(label + name_n + 4, 3);      /* × and the space after it */
        x += w;
    }
    fb_puts(bar);
    while (x < screen_w) {
        fb_write(" ", 1);
        x++;
    }
    fb_puts(options_base_sgr());
}

void draw_editor_area() {
    int has_sel, sy1 = 0, sx1 = 0, sy2 = 0, sx2 = 0;
    has_sel = sel_range(&sy1, &sx1, &sy2, &sx2);
    draw_block = has_sel && editor.sel_block;
    brace_y1 = brace_x1 = brace_y2 = brace_x2 = -1;
    if (options.brace) {
        int ay, ax, by, bx;
        if (brace_match_for_cursor(editor.lines, editor.line_count,
                                   editor.cursor_y, editor.cursor_x, &ay, &ax, &by, &bx)) {
            brace_y1 = ay; brace_x1 = ax;
            brace_y2 = by; brace_x2 = bx;
        }
    }
    if (draw_block) sel_block_cols(&sx1, &sx2);   /* block: columns instead of byte offsets */

    /* Token colors need the parser state at the top visible line, so scan the lines above it first.
       The scan runs again each redraw; it is cheap next to the terminal output. */
    SynLang lang = options.syntax ? syntax_lang_effective(editor.filename, editor.syn_override) : SYN_PLAIN;
    int st = SYN_ST_NONE;
    /* Start the parser SYN_LOOKBACK lines above the screen, not at line 0, so huge files stay quick. */
    int first = editor.scroll_y - SYN_LOOKBACK;
    if (first < 0) first = 0;
    if (lang != SYN_PLAIN) {
        for (int f = first; f < editor.scroll_y && f < editor.line_count; f++) {
            const Line *ln = &editor.lines[f];
            unsigned char *kb = kind_buffer(ln->len);
            if (ln->len > 0 && !kb) { lang = SYN_PLAIN; break; }   /* out of memory: plain text */
            st = syntax_scan_line(lang, st, ln->text, ln->len, kb);
        }
    }

    /* One file line can take several screen rows when word wrap is on. Its token
       kinds are scanned once and reused for each of its rows. */
    int tw = text_w();
    int last_row = screen_h - 3;
    int screen_row = TEXT_TOP;
    int file_line = editor.scroll_y;
    while (screen_row <= last_row) {
        const unsigned char *kinds = NULL;
        int rows = 1;
        if (file_line < editor.line_count) {
            const Line *ln = &editor.lines[file_line];
            if (lang != SYN_PLAIN) {
                unsigned char *kb = kind_buffer(ln->len);
                if (kb) {
                    st = syntax_scan_line(lang, st, ln->text, ln->len, kb);
                    kinds = kb;
                }
            }
            if (options.wrap) rows = utf8_wrap_rows(ln->text, ln->len, tw);
        }

        for (int r = 0; r < rows && screen_row <= last_row; r++, screen_row++) {
            fb_gotoxy(text_x0(), screen_row);
            if (file_line >= editor.line_count) {
                draw_row(file_line, 0, 0, 0, 0, editor.scroll_x, NULL, has_sel, sy1, sx1, sy2, sx2);
            } else if (options.wrap) {
                const Line *ln = &editor.lines[file_line];
                int start, end, start_col;
                utf8_wrap_row(ln->text, ln->len, tw, r, &start, &end, &start_col);
                draw_row(file_line, r == 0, start, end, start_col, start_col, kinds, has_sel, sy1, sx1, sy2, sx2);
            } else {
                draw_row(file_line, 1, 0, editor.lines[file_line].len, 0, editor.scroll_x,
                         kinds, has_sel, sy1, sx1, sy2, sx2);
            }
        }
        file_line++;
    }

    /* Message row: left blank here; messages are printed over it */
    char blank[screen_w];
    memset(blank, ' ', screen_w - 1);
    fb_gotoxy(0, screen_h - 2);
    fb_write(blank, screen_w - 1);
}

void refresh_screen() {
    fb_reset();
    fb_puts("\x1b[?25l");   // hide cursor while drawing
    fb_puts(options_base_sgr());

    draw_menu_bar();
    draw_tab_bar();
    draw_editor_area();
    sidebar_draw();
    aichat_draw();
    agentpane_draw();
    draw_dropdown();
    draw_status_line();

    /* Leave the color scheme active so message and prompt rows match */
    fb_puts(options_base_sgr());

    Line *cur = &editor.lines[editor.cursor_y];
    int screen_x, screen_y;
    if (options.wrap) {
        /* Rows of the lines above the cursor's line, then the cursor's row within its line */
        int crow, ccol;
        utf8_wrap_cursor(cur->text, cur->len, text_w(), editor.cursor_x, &crow, &ccol);
        screen_y = TEXT_TOP + crow;
        for (int f = editor.scroll_y; f < editor.cursor_y; f++) screen_y += line_rows(f);
        screen_x = ccol + gutter_w() + text_x0();
    } else {
        screen_x = utf8_col(cur->text, cur->len, editor.cursor_x) - editor.scroll_x + gutter_w() + text_x0();
        screen_y = editor.cursor_y - editor.scroll_y + TEXT_TOP;
    }
    aicomplete_draw(screen_x, screen_y, text_x0() + gutter_w(), text_w());
    /* With the AI chat focused, the cursor sits in its input box */
    int chat_cursor = aichat_cursor(&screen_x, &screen_y);
    if (!chat_cursor) chat_cursor = sidebar_cursor(&screen_x, &screen_y);   /* same: on the selected tree row */
    fb_gotoxy(screen_x, screen_y);
    /* After a wheel scroll the cursor can be off screen: keep the hardware cursor hidden */
    int visible = chat_cursor || (editor.cursor_y >= editor.scroll_y &&
                  screen_y >= TEXT_TOP && screen_y < TEXT_TOP + TEXT_ROWS);
    /* The agent pane has no cursor of its own: hide it while the pane has focus */
    if (visible && !agentpane_focused()) fb_puts("\x1b[?25h");   // show cursor

    // One write for the whole frame
    fb_flush();
}

/* ---- Status messages and prompts (bottom row, screen_h-2) ---- */

/* Shows a message briefly; the next redraw clears it. */
void show_message(const char *msg) {
    gotoxy(0, screen_h - 2);
    printf("%-*s", screen_w - 1, msg);
    fflush(stdout);
#ifdef _WIN32
    Sleep(900);
#else
    sleep(1);
#endif
}

/* Reads a line of text on the prompt row. Enter accepts, Esc cancels.
   Reads char-by-char so it works in raw mode (POSIX) and cooked mode alike.
   Returns 1 if a non-empty line was entered. */
static int prompt_impl(const char *msg, char *buf, int size, int mask, int prefill) {
    int len = 0;
    if (prefill) {
        buf[size - 1] = '\0';
        len = (int)strlen(buf);
    } else {
        buf[0] = '\0';
    }

    gotoxy(0, screen_h - 2);
    printf("%-*s", screen_w - 1, "");
    gotoxy(0, screen_h - 2);
    printf("%s", msg);
    if (len > 0) printf("%s", buf);   /* prefilled text is shown for editing */
    fflush(stdout);
    set_cursor_visibility(1);

    while (1) {
        int c = getch_prompt();              /* 0 = non-text key, -1 = nothing usable */
        if (c < 0) continue;
        if (c == 13 || c == 10) break;
        if (c == KEY_PASTE) {                // pasted text: first line only, appended
            int plen = 0;
            char *text = term_take_paste(&plen);
            if (text) {
                int start;
                int end = clip_single_line(text, plen, &start);
                for (int i = start; i < end; ) {
                    int cp;
                    int n = utf8_decode(text + i, end - i, &cp);
                    if (n <= 0) { i++; continue; }        /* not valid UTF-8: skip the byte */
                    if (cp < 32 || cp == 127) { i += n; continue; }
                    if (len + n >= size) break;           /* keep room for the NUL */
                    memcpy(buf + len, text + i, n);
                    len += n;
                    buf[len] = '\0';
                    if (mask) putchar('*');
                    else fwrite(text + i, 1, n, stdout);
                    i += n;
                }
                free(text);
                fflush(stdout);
            }
            continue;
        }
        if (c == 27) {                       // Esc: cancel
            buf[0] = '\0';
            return 0;
        }
        if (c == 8 || c == 127) {            // Backspace: remove one whole character
            if (len > 0) {
                int p = utf8_prev(buf, len, len);
                int w = mask ? 1 : utf8_width(buf + p, len - p);
                len = p;
                buf[len] = '\0';
                for (int i = 0; i < w; i++) printf("\b \b");
                fflush(stdout);
            }
            continue;
        }
        if (c >= 32 && c != 127 && (c < 0x80 || c >= 0xA0) && c < KEY_BASE) {
            char enc[4];
            int n = utf8_encode(c, enc);
            if (len + n < size) {
                memcpy(buf + len, enc, n);
                len += n;
                buf[len] = '\0';
                if (mask) putchar('*');   /* secret: show one * per character */
                else fwrite(enc, 1, n, stdout);
                fflush(stdout);
            }
        }
    }
    buf[len] = '\0';
    return 1;
}

int prompt_line_opt(const char *msg, char *buf, int size) {
    return prompt_impl(msg, buf, size, 0, 0);
}

int prompt_line(const char *msg, char *buf, int size) {
    return prompt_line_opt(msg, buf, size) && buf[0] != '\0';
}

int prompt_line_secret(const char *msg, char *buf, int size) {
    return prompt_impl(msg, buf, size, 1, 0);
}

int prompt_line_prefill(const char *msg, char *buf, int size) {
    return prompt_impl(msg, buf, size, 0, 1) && buf[0] != '\0';
}

void show_help(void) {
    clear_screen();
    printf("VELO Help\n\n");
    printf("Menu Access:\n");
    printf("  F10 or Alt      - Activate menu bar\n");
    printf("  Alt+F           - Open File menu\n");
    printf("  Alt+E           - Open Edit menu\n");
    printf("  Alt+S           - Open Search menu\n");
    printf("  Alt+O           - Open Options menu\n");
    printf("  Arrow Keys      - Navigate menus\n");
    printf("  Enter           - Select menu item\n");
    printf("  N/O/S/A/E/Q/W/T/V/X - Pick File menu item (New/Open/Save/Save As/Recent/Quick Open/Close Tab/Next/Previous/Exit)\n");
    printf("  F/N/R/G         - Pick Search menu item (Find/Find Next/Replace/Go to Line)\n");
    printf("  U/R/X/C/P/A/I/E - Pick Edit menu item (Undo/Redo/Cut/Copy/Paste/Select All/Ask AI/Explain)\n");
    printf("  T/L/C/N/Y/W/A   - Options: tab width / line endings / colors / line numbers / syntax / word wrap / AI setup (menu stays open)\n");
    printf("  Open (O)        - Browse folders (Enter=open, T=type a name, R=recent)\n");
    printf("  Save As         - Browse folders, type the file name, Enter=save\n");
    printf("  ESC             - Close menu\n\n");
    printf("Keyboard Shortcuts:\n");
    printf("  Ctrl+N          - New tab\n");
    printf("  Ctrl+O          - Open file (in a new tab)\n");
    printf("  Ctrl+E          - Recent files (open one in a new tab)\n");
    printf("  Ctrl+P          - Quick open (type part of a file name, searches all folders)\n");
    printf("  Ctrl+S          - Save file\n");
    printf("  Ctrl+W          - Close tab\n");
    printf("  F6 / F7         - Next / previous tab (or click a tab)\n");
    printf("  Ctrl+Z / Ctrl+Y - Undo / Redo\n");
    printf("  Ctrl+X/C/V      - Cut / Copy / Paste\n");
    printf("  Ctrl+A          - Select all\n");
    printf("  Ctrl+F / F3     - Find / Find next\n");
    printf("  Ctrl+R          - Replace (Y/N/A=all, Esc=stop)\n");
    printf("  Ctrl+G          - Go to line\n");
    printf("  Alt+G           - Git panel (status, diff, commit, push, branch, merge; Enter = file diff, D = AI commit message)\n");
    printf("  Alt+Space       - AI autocomplete (also Ctrl+Space) (Tab accepts, any other key dismisses)\n");
    printf("  Alt+I           - Ask AI (instruction + selection, one undo step)\n");
    printf("  Alt+B           - File tree sidebar ([+]/[-] expand, double-click or Enter opens; n new file, N new folder, c copy, v paste, h hide noise; right-click menu)\n");
    printf("  Alt+J           - AI chat sidebar (can read project files; ^S applies a proposed edit)\n");
    printf("  Alt+P           - Plan mode in the AI chat (read-only; ^S approves the plan)\n");
    printf("  Alt+A           - Agent pane: Claude Code, OpenCode and Kilo in this folder (Enter = details)\n");
    printf("  Ctrl+Q          - Exit\n\n");
    printf("AI:\n");
    printf("  Set up once in Options > AI setup (provider, model, base URL, key).\n");
    printf("  Env var ANTHROPIC_API_KEY / OPENAI_API_KEY overrides the stored key.\n");
    printf("  Text is only sent when you use an AI feature.\n\n");
    printf("Editing:\n");
    printf("  Arrow Keys      - Move cursor\n");
    printf("  Home / End      - Start / end of line\n");
    printf("  PgUp / PgDn     - Up / down one screen\n");
    printf("  Ctrl+Left/Right - Previous / next word\n");
    printf("  Ctrl+Home/End   - Start / end of file\n");
    printf("  Shift+Arrows    - Select text (Shift works with the keys above too)\n");
    printf("  Alt+Shift+Arrows - Block (rectangular) select\n");
    printf("  Insert          - Toggle insert/overwrite mode\n");
    printf("  Delete          - Delete character\n");
    printf("  Backspace       - Backspace\n");
    printf("  Enter           - New line\n");
    printf("  Tab             - Insert spaces (tab width in Options)\n\n");
    printf("Files are read and saved as UTF-8.\n\n");
    printf("Press any key to continue...");
    fflush(stdout);
    getch_prompt();
    clear_screen();
}
