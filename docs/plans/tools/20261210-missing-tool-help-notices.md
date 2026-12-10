# Help notices for missing external tools

## Context
README "Optional external tools" lists git, gh, curl, wl-paste/xclip/xsel. Today velo only half handles them being absent:

| Tool | Now |
| --- | --- |
| curl (`aiask.c`, `aifetch.c`, `aiasync.c`) | `popen` runs via `sh`, so a missing curl is exit 127 and shows "AI request failed (curl exit 127)". The "is it installed?" text only fires if popen itself fails (almost never). No install help. |
| git (`gitmodal.c` `run_cmd`, `load_status`) | Panel shows the shell's raw "sh: git: not found" text. `gitinfo.c` reads `.git` directly, so the status line is fine. Sidebar colours (`sidebar.c` `load_git`) silently show nothing (acceptable). |
| gh (`gitmodal.c` N key) | Handled on 127: "GitHub CLI (gh) not found. Install it and run gh auth login." Not OS specific. |
| wl-paste/xclip/xsel (`clipboard.c` `sys_clip_read`) | Silent fallback to the internal clipboard. If it is empty, says "Nothing to paste. Ctrl+Shift+V pastes from other apps." Misleading on Linux with no helper. |

## Approach
1. **New pure module `src/tooluse.c/.h`** (own module per CLAUDE.md, added to `SOURCES`/`HEADERS`):
   - `int tool_exists(const char *name)`: scan `PATH` for an executable (POSIX `access(X_OK)`; Windows `SearchPathA` with `.exe`). No process spawned.
   - `const char *tool_hint(ToolId)` with `TOOL_GIT, TOOL_GH, TOOL_CURL, TOOL_CLIP`. Returns a one-line, OS-specific notice chosen at compile time:
     - Windows: `winget install Git.Git` / `GitHub.cli`; curl ships with Windows 10+ (`curl.exe`), else `winget install cURL.cURL`.
     - macOS (`__APPLE__`): `brew install git|gh|curl`; clipboard needs nothing (`pbpaste` is built in).
     - Linux: `sudo apt install git curl` (Debian/Ubuntu) or `dnf`/`pacman` equivalent; gh via https://cli.github.com; clipboard: `wl-clipboard` (Wayland) or `xclip` (X11).
   - Keep strings short enough for the one message row (`screen_w` can be 40); long form goes in the viewer/panel where there is room.
   - Unit tests `tests/test_tooluse.c` (hint is non-empty and names the tool for every id; `tool_exists("sh")` true / a bogus name false on POSIX), wired into `make test`.
2. **curl**: in `ai_ask` (aiask.c), `aifetch_url` (aifetch.c) and `aiasync_start` (aiasync.c), check `tool_exists("curl")` first, and also map exit 127 (POSIX) to the same notice. Message becomes e.g. "curl not found. Install: sudo apt install curl". Add the 127 case to `ai_curl_error` (ai.c) so the three paths share it, with a test in `tests/test_ai.c`.
3. **git**: in `gitmodal.c`, check `tool_exists("git")` at panel entry; if missing, show the panel in its "not a git repository" slot with the hint, skip all git commands. Also treat exit 127 from `run_cmd` as missing git. Sidebar `load_git` skips quietly when git is absent (avoid spawning a failing process every 3 s). Alt+G caller and the `I`/`N` keys must not run `git init` etc. when git is missing.
4. **gh**: replace the existing 127 message with `tool_hint(TOOL_GH)`; also check `tool_exists("gh")` before the repo-name prompt so the user is not asked questions first. Also handle **installed but not logged in**: before the prompt, run `gh auth status` through `run_cmd` (exit 0 = logged in). If non-zero, stop with "gh is not logged in. Run: gh auth login" (same text on every OS; it is the same command everywhere). Also map a failed `gh repo create` whose output contains "gh auth login" / "authentication" to that same notice, in case the token expires mid-run. Same idea for git: a push that fails on credentials already shows git's own output in the panel, so no change there.
5. **Clipboard** (Linux only): in `clip_paste`, when no helper exists (`tool_exists` for all of wl-paste/xclip/xsel false) and there is no internal text, show the clip hint instead of "Nothing to paste". Do not nag on every paste when the internal clipboard has text; show it at most once per session. OSC 52 copy needs no tool, so no notice there.
6. **README**: add a short per-OS install line under "Optional external tools"; update CLAUDE.md module list with `tooluse.c`.

## Regression checks (callers)
- `ai_curl_error` is used by aiask/aiasync/aifetch: new 127 case must not alter other codes.
- `run_cmd` callers in gitmodal.c all go through `load_status` or user actions; the missing-git guard sits above them.
- `sys_clip_read` behaviour unchanged when a helper exists.
- Windows build: `tooluse.c` has the `#ifdef _WIN32` branch; no POSIX-only headers leak.

## Verification
- `make` and `make test` pass.
- Run velo with a stripped PATH (`PATH=/nonexistent ./velo`, or a temp dir containing only what is needed) to confirm: Ask AI shows the curl notice, Alt+G shows the git notice, Ctrl+V with no clipboard helper shows the clip notice. (Testing is yours per your workflow; this is what to try.)
