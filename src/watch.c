/* Detects when the file open in the active tab changes on disk. Polled from the
   main loop's idle tick (stat only, no threads), so it also works on Windows.
   Only named tabs are checked. The recorded state lives in Editor, so it moves
   with the tab. */
#define _POSIX_C_SOURCE 200809L   /* st_mtim (nanosecond mtime) under -std=c99 */
#ifdef __APPLE__
    #define _DARWIN_C_SOURCE      /* st_mtimespec is hidden by _POSIX_C_SOURCE on macOS */
#endif
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "editor.h"
#include "buffer.h"
#include "term.h"
#include "ui.h"
#include "clipboard.h"
#include "files.h"
#include "undo.h"
#include "recovery.h"
#include "tabs.h"
#include "options.h"
#include "watch.h"

/* Reads the file's mtime (seconds and nanoseconds) and size. Returns 0 if it cannot be stat'ed.
   Windows' stat has only whole seconds, so its nanoseconds are always 0. */
static int disk_state(const char *name, long *mtime, long *mtime_ns, long *size) {
    struct stat st;
    if (stat(name, &st) != 0) return 0;
    *mtime = (long)st.st_mtime;
#if defined(__APPLE__)
    *mtime_ns = (long)st.st_mtimespec.tv_nsec;
#elif !defined(_WIN32)
    *mtime_ns = (long)st.st_mtim.tv_nsec;
#else
    *mtime_ns = 0;
#endif
    *size = (long)st.st_size;
    return 1;
}

void watch_record(void) {
    long mtime = 0, mtime_ns = 0, size = 0;
    if (!disk_state(editor.filename, &mtime, &mtime_ns, &size)) {
        mtime = 0;
        mtime_ns = 0;
        size = 0;
    }
    editor.disk_mtime = mtime;
    editor.disk_mtime_ns = mtime_ns;
    editor.disk_size = size;
}

/* Reloads the file from disk, keeping the cursor where it was (clamped). */
static void reload_from_disk(void) {
    FILE *in = fopen(editor.filename, "rb");
    if (!in) {
        show_message("Could not reload the file.");
        watch_record();
        return;
    }

    int cy = editor.cursor_y;
    int cx = editor.cursor_x;
    int sy = editor.scroll_y;

    load_stream(in);   /* clears undo and sets the line ending from the file */
    fclose(in);

    if (cy >= editor.line_count) cy = editor.line_count - 1;
    if (cy < 0) cy = 0;
    if (cx > editor.lines[cy].len) cx = editor.lines[cy].len;
    /* don't stop inside a UTF-8 sequence */
    while (cx > 0 && (((unsigned char)editor.lines[cy].text[cx]) & 0xC0) == 0x80) cx--;

    editor.cursor_y = cy;
    editor.cursor_x = cx;
    editor.scroll_y = sy;   /* adjust_scroll() corrects it on the next pass */
    sel_clear();
    editor.modified = 0;
    recovery_discard_name(editor.filename);   /* any backup predates the disk version */
    watch_record();
    show_message("Reloaded from disk.");
}

/* Centered modal: "File changed on disk". Only Y and N answer it; every other key,
   Esc, Enter and mouse input is ignored so the question can't be dismissed by accident. */
static void draw_reload_modal(void) {
    const char *rows[] = {
        "File changed on disk",
        editor.filename,
        editor.modified ? "Reload and lose your changes?" : "Reload from disk?",
        "",
        "(Y)es  /  (N)o"
    };
    int nrows = (int)(sizeof rows / sizeof rows[0]);

    int inner = 0;
    for (int i = 0; i < nrows; i++) {
        int l = (int)strlen(rows[i]);
        if (l > inner) inner = l;
    }
    if (inner > screen_w - 4) inner = screen_w - 4;   /* keep a margin each side */
    if (inner < 1) inner = 1;

    int w = inner + 2;
    int h = nrows + 2;
    int x0 = (screen_w - w) / 2;
    int y0 = (screen_h - h) / 2;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;

    const char *sgr = options_chrome_sgr(CH_STATUS);

    printf("%s", sgr);
    /* box-drawing characters (UTF-8, one cell each), same as the menu dropdown */
    gotoxy(x0, y0);
    printf("\xe2\x94\x8c");                          /* top-left corner */
    for (int i = 0; i < inner; i++) printf("\xe2\x94\x80");
    printf("\xe2\x94\x90");                          /* top-right corner */

    for (int r = 0; r < nrows; r++) {
        int len = (int)strlen(rows[r]);
        if (len > inner) len = inner;   /* byte cut: a long UTF-8 name may split a character */
        int left = (inner - len) / 2;
        gotoxy(x0, y0 + 1 + r);
        printf("\xe2\x94\x82%*s%.*s%*s\xe2\x94\x82", left, "", len, rows[r], inner - len - left, "");
    }

    gotoxy(x0, y0 + h - 1);
    printf("\xe2\x94\x94");                          /* bottom-left corner */
    for (int i = 0; i < inner; i++) printf("\xe2\x94\x80");
    printf("\xe2\x94\x98");                          /* bottom-right corner */
    printf("%s", options_base_sgr());
    fflush(stdout);
}

/* Asks whether to reload. Y reloads; N keeps the buffer and stops asking about this
   disk state. Any other key is ignored. */
static void ask_reload(void) {
    draw_reload_modal();

    while (1) {
        int c = getch_prompt();
        if (c == 'y' || c == 'Y') {
            reload_from_disk();
            return;
        }
        if (c == 'n' || c == 'N') {
            watch_record();   /* keep the buffer; stop asking about this change */
            return;
        }
        /* everything else (including -1 read timeouts and Esc) is ignored */
    }
}

int watch_tick(void) {
    if (!tab_named(tab_current())) return 0;
    if (editor.filename[0] == '\0') return 0;

    long mtime = 0, mtime_ns = 0, size = 0;
    if (!disk_state(editor.filename, &mtime, &mtime_ns, &size)) return 0;   /* deleted or moved: stay quiet */
    if (mtime == editor.disk_mtime && mtime_ns == editor.disk_mtime_ns && size == editor.disk_size) return 0;

    ask_reload();
    return 1;
}
