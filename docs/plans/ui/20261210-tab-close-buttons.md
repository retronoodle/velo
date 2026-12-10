# Tab close buttons

## Context
Tabs can only be closed with Ctrl+W / File menu. Add a clickable `×` on each tab, visually split from the file name.

## Design
Tab label becomes `" name* │× "`: the existing name part, then a dim `│` divider and a `×` button, then a trailing space. (Unsaved `*` stays next to the name, before the divider.)

## Changes
1. `src/tabs.c`
   - `tab_bar_label`: format `" %.*s%s │× "`. All width math (`label_cells`, `tab_bar_range`, `tab_bar_hit`) already derives from this label, so layout stays consistent.
   - Add `int tab_bar_close_hit(int x)`: returns the tab index when column `x` is on that tab's `×` (the `×` cell plus the trailing space, i.e. the last 2 cells), else -1. Declare in `tabs.h`.
2. `src/ui.c` `draw_tab_bar`: the marker logic currently assumes the label ends with `"* "`. Rework to split the label into name part / divider+× tail (last 4 bytes of the label are `" │× "`, so tail = `│`(3 bytes) `×`(2 bytes UTF-8)... compute by searching back from the end), draw the name in the tab's sgr, `*` in `CH_WARN`, the `│` in `CH_WARN`-free dim (reuse the bar sgr; use `\x1b[2m` dim then restore), `×` in the tab sgr.
3. `src/mouse.c` tab-bar click (line ~171): if `tab_bar_close_hit(ev->x) >= 0`, `tab_switch(i)` then `return ACT_CLOSE_TAB` (run_action calls `do_close_tab`, which already prompts for unsaved changes). Else existing switch behaviour.

## Regression checks
- Callers of `tab_bar_label`/`label_cells`: only tabs.c and ui.c. Label is a few cells wider, so fewer tabs fit before the bar scrolls (handled by `tab_bar_range`).
- Mouse ACT return path: confirm main loop passes `mouse_handle`'s action to `run_action` (as it does for `menu_click`).
- Last tab: `do_close_tab` behaviour unchanged (same as Ctrl+W).
- `tests/` has no tab-bar tests; run `make test` and `make` to confirm nothing breaks.

## Verification
`make && make test`, open 2-3 files, click `×` on active and inactive tabs, on a modified tab (should prompt), and confirm clicking the name still just switches.
