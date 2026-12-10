# Word-boundary soft wrap

## Context
With Options > Word wrap on, rows break exactly at the text width, so words are cut mid-word (see screenshot). The break should fall after the last space/tab that fits; only a word wider than the whole row is still split.

## Where
All soft-wrap math is in three pure functions in `src/utf8.c` (`utf8_wrap_rows`, `utf8_wrap_row`, `utf8_wrap_cursor`), each with its own copy of the same loop. Callers (ui.c `draw_editor_area`, buffer.c `line_rows`/`cursor_set_wrapped`, viewer.c, aichat.c input box) only go through these, so one fix covers the editor, viewer and chat input. `chatmd_row` (chat log) is already word-aware; untouched.

## Change (surgical, utf8.c only)
1. Add one static helper, e.g. `wrap_next(text, len, tw, pos, abs_col, &end, &end_col)`: starting a row at `pos`, scan chars (same `utf8_cell_w` width math). Remember `brk` = byte after the last space/tab seen in this row (and its column). On the first char that doesn't fit:
   - if it is a space/tab: it hangs on the current row (no leading space on the next row); break after it.
   - else if `brk > pos`: break at `brk`.
   - else (no space in the row, word wider than row): hard break here, as today.
2. Rewrite `utf8_wrap_rows`, `utf8_wrap_row`, `utf8_wrap_cursor` as loops over `wrap_next`, so all three always agree on row boundaries. Keep the semantics: every line has ≥1 row; past-last-row returns start=len; a byte equal to a row's end belongs to the next row, except byte==len stays on the last row; cursor col clamped to `tw-1` (existing line 247 rule).
3. Check `draw_row` (ui.c) clips at the row's `end`/`tw` so a hanging trailing space can't draw past the text area; adjust only if it doesn't.

## Callers to confirm (regression check)
- ui.c:443-491, buffer.c:113-177 (Up/Down, clicks via `cursor_set_wrapped`), mouse click→column math, viewer.c:152, aichat.c:296-523 (input box) — all use start/end/start_col, so no signature change; verify none assume rows are exactly `tw` wide.

## Tests
Update `tests/test_utf8.c` (existing wrap cases use no spaces, so they should still pass unchanged — hard-split fallback). Add: `"hello world"` at tw 8 → `"hello "`|`"world"`; word longer than tw still splits; wide (CJK) char + space; tab as break point; cursor on first char of a wrapped word lands on next row col 0; end-of-text cursor; trailing-space overflow hangs. Run `make test` and `make`.
