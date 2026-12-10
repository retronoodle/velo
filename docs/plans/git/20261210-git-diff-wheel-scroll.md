# Mouse-wheel scrolling in the git diff viewer

## Context
Clicking a file in the Alt+G git panel opens its diff in `view_diff` (viewer.c). That viewer only scrolls with Up/Down. It reads keys with `read_key()`, which swallows mouse events, so the wheel does nothing.

## Change (src/viewer.c only, `view_impl`)
1. Read with `read_key_wait(-1)` instead of `read_key()` (same as gitmodal.c:1525). `-1` (unmapped key) -> `continue`.
2. Add a `KEY_MOUSE` branch next to KEY_UP/KEY_DOWN: `term_get_mouse(&ev)`; `MEV_WHEEL_UP` -> `top -= 3`, `MEV_WHEEL_DOWN` -> `top += 3`, clamped to `[0, max_top]`. Any other mouse event: `continue` (no redraw).
3. Update the status hint to " Up/Down/Wheel Scroll  Esc Close".

## Callers checked
`view_text` and `view_diff` share `view_impl`, so Explain, plan view, chat `^E` and the git diff all get wheel scrolling. Nothing else calls the loop. Keyboard behavior and resize handling are unchanged. Other mouse events (clicks) are ignored, as before. `read_key_wait(-1)` still returns KEY_RESIZE, so the resize path keeps working.

## Verification
`make` and `make test` (no unit tests are affected). Tim tests by hand.
