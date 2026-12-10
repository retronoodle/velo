# Navigation keys

## Context

Home, End, PgUp, PgDn and Ctrl+arrows do nothing in velo: `term.c` returns -1 for those sequences. This adds them to the editor text area, with Shift to select.

## Behaviour

| Key | Action |
| --- | --- |
| Home / End | Start / end of the line (of the screen row when word wrap is on) |
| PgUp / PgDn | Move cursor and view by `TEXT_ROWS - 1` rows |
| Ctrl+Left / Right | Previous word start / next word end, crossing line breaks |
| Ctrl+Home / End | Start / end of the file |
| Shift + any of the above | Same move, extending the selection |

- Without Shift the selection is cleared, as the arrows do now.
- "Word" means the same as double-click select: letters, digits, `_` and non-ASCII; punctuation is its own run.

## Changes

1. **`src/term.h`**: 16 codes from `KEY_BASE + 1030`: `KEY_HOME`, `KEY_END`, `KEY_PGUP`, `KEY_PGDN`, `KEY_WORD_LEFT`, `KEY_WORD_RIGHT`, `KEY_DOC_START`, `KEY_DOC_END`, and a `KEY_SHIFT_*` version of each.

2. **`src/term.c`**
   - POSIX (`read_key_any`): `ESC[H`, `ESC[F`, `ESC OH`, `ESC OF`, `ESC[1~`/`7~` (Home), `4~`/`8~` (End), `5~`/`6~` (PgUp/PgDn).
   - POSIX modified forms: `ESC[1;m{H,F,C,D}` and `ESC[{n};m~`, where m = 2 Shift, 5 Ctrl, 6 Ctrl+Shift. Existing Shift and Alt+Shift arrows stay as they are.
   - Windows (`read_key_wait`): `VK_HOME`, `VK_END`, `VK_PRIOR`, `VK_NEXT`, and Ctrl state for these and Left/Right.

3. **`src/utf8.c/.h`**: pure `utf8_word_left()` / `utf8_word_right()` within one line. Move `word_class` here from `mouse.c` and have `select_word_at_cursor` use it, so there is one definition of a word.

4. **`src/buffer.c/.h`**, next to `move_cursor`: `cursor_home`, `cursor_end`, `cursor_page(dir)`, `cursor_word(dir)`, `cursor_doc_start`, `cursor_doc_end`.
   - Each calls `undo_break_group()` and `adjust_scroll()`.
   - Wrapped Home/End reuse `utf8_wrap_cursor` and `cursor_set_wrapped`.
   - Paging with wrap off is one jump, so the column is kept; with wrap on it steps screen rows through `move_cursor`.

5. **`src/velo.c`**: the new cases in the editing switch (`sel_clear()` or `sel_extend()`, then the move).

6. **`src/aichat.c`, `src/sidebar.c`**: add all 16 codes to the "swallow" lists in `aichat_key` and `sidebar_key`. Without this they fall through and move the document cursor while a pane has focus.

7. **Docs**: add the keys to `show_help()` in `src/ui.c` and the keyboard section of `CLAUDE.md`.

## Not included

- Home/End/PgUp/PgDn inside the chat input, file tree, file browser, Quick Open, viewer and prompts. They ignore the keys, as today. This can be a follow-up.
- Block (Alt+Shift) variants and Ctrl+Backspace/Delete.

## Verification

- Add word-movement cases to `tests/test_utf8.c`: start and end of line, punctuation runs, repeated spaces, multi-byte characters.
- `make` builds with no new warnings and `make test` passes.
- The Windows branch can't be compiled here, so it is checked by reading only.

Note: some terminals keep Shift+PgUp/PgDn for their own scrollback, so velo may never receive those two.
