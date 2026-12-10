/* UTF-8 helpers: decode/encode, character boundaries and display width. */
#ifndef UTF8_H
#define UTF8_H

/* Decodes one character at s[0..len). Returns bytes consumed (1..4).
   Invalid sequences consume one byte and set *cp to -1. */
int utf8_decode(const char *s, int len, int *cp);

/* Encodes cp into out (at least 4 bytes). Returns bytes written. */
int utf8_encode(int cp, char *out);

/* Display columns for a code point: 0 (combining), 1, or 2 (wide). */
int cp_width(int cp);

/* Tab stop width for utf8_cell_w (set from options.tab_width). */
void utf8_set_tab_width(int w);

/* Display columns a character takes when it starts at display column col.
   A tab fills to the next tab stop; other C0 controls and DEL show as ^X (2 columns);
   everything else is cp_width. */
int utf8_cell_w(int cp, int col);

/* 1 for C0 controls and DEL (drawn as ^X), 0 otherwise. Tabs are not included. */
int utf8_is_c0_ctrl(int cp);

/* Writes the two-character ^X label for a control code point (see utf8_is_c0_ctrl). */
void utf8_ctrl_label(int cp, char out[2]);

/* Byte offset of the start of the character after the one at i (i < len). */
int utf8_next(const char *text, int len, int i);

/* Byte offset of the start of the character before i (i > 0). */
int utf8_prev(const char *text, int len, int i);

/* Word class of a byte: 0 word (letters, digits, '_', any non-ASCII byte),
   1 blank, 2 punctuation. Runs of one class make up a word. */
int utf8_word_class(unsigned char c);
/* Start of the run before i / end of the run after i, skipping blanks first. */
int utf8_word_left(const char *text, int len, int i);
int utf8_word_right(const char *text, int len, int i);

/* Display column of byte offset i on a line. */
int utf8_col(const char *text, int len, int i);

/* Byte offset of the character whose start is at or before display column col. */
int utf8_byte_at_col(const char *text, int len, int col);

/* Total display width of text[0..len). */
int utf8_width(const char *text, int len);

/* Soft wrap at tw columns. Each line has at least one row. */
int utf8_wrap_rows(const char *text, int len, int tw);

/* Byte range [start, end) of wrap row `row`, and the display column where it starts.
   Rows past the last one give start = end = len. */
void utf8_wrap_row(const char *text, int len, int tw, int row,
                   int *start, int *end, int *start_col);

/* Wrap row and display column within that row (clamped to tw-1) of byte offset `byte`. */
void utf8_wrap_cursor(const char *text, int len, int tw, int byte,
                      int *row, int *col);

#endif
