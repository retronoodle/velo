# Commit draft box: open at top-left

## Context
When the AI drafts a commit message (git panel, `D`), `msgedit_set` puts the cursor at the end, so the box opens scrolled to the bottom. We want the cursor at the top-left so the draft reads top to bottom.

## Change
`src/gitmodal.c`, `do_draft_commit()` (~line 1195): right after `msgedit_set(&cmsg, draft);` add `cmsg.cur = 0; cmsg.goal = -1;`. `dtop`/`dleft` are already reset to 0, and `box_clamp` keeps the view at the top since the cursor is on line 0, col 0.

Not touching `msgedit_set` itself: its tests (`tests/test_msgedit.c`) rely on cursor-at-end, and this is its only production caller.

Regression check: `msgedit_set` has one caller in `src/` (gitmodal.c:1195). Other box paths (E reopen, typing, paste) don't call it, so a user's edits and cursor are untouched.

## Verification
`make test` (msgedit tests unchanged), `make`, then in the git panel press `D` and confirm the box opens with the cursor at the top-left.
