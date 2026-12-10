# Agent monitor pane

## Context
Show the coding agents (Claude Code, OpenCode, Kilo Code) working in velo's startup folder (or below it) in a
right-hand pane: what each is doing, whether it needs you, and basic stats. All of it is read from files the
tools already write. velo never writes to them and sends nothing anywhere.

Two priorities: cheap to run from C, and nothing for the user to install or set up.

## SQLite: loaded at runtime
OpenCode and Kilo keep their data in SQLite. velo loads the system library with `dlopen` when it first needs it.

| | Effect |
|---|---|
| To build velo | nothing new (no `libsqlite3-dev`, no headers, no vendored source) |
| To run velo | nothing new; `libsqlite3.so.0` is already on practically every Linux desktop |
| If it's missing | velo runs as before, Claude cards work, the pane shows a one-line install hint |

- New `src/sqlitedyn.c/.h`: tries `libsqlite3.so.0` (`libsqlite3.dylib` on macOS) and resolves only what we use
  (`open_v2`, `close_v2`, `busy_timeout`, `prepare_v2`, `bind_*`, `step`, `column_*`, `finalize`, `exec` for
  test fixtures), with our own prototypes and constants.
- Makefile: add `-ldl` (needed on older glibc).
- `tooluse.c/.h`: add `TOOL_SQLITE` and its hint (`sudo apt install libsqlite3-0`).
- README, "Optional external tools": one row for the agent pane (`libsqlite3`, usually already present).

## Efficiency
Rules, in order of how much they save:

1. **Self-throttle.** POSIX `read_key_wait` returns every ~100 ms whatever is asked (VTIME, `term.c:632`).
   `agents_tick()` checks `term_ticks_ms()` and scans at most once a second.
   **With the pane closed it returns immediately:** no agent files are read and SQLite isn't loaded.
2. **`stat` first.** Remember mtime (nanoseconds) and size per source; parse only what changed. For SQLite
   watch both `.db` and `-wal`, since new writes land in `-wal`.
3. **Never read a whole transcript.** First sight: last 256 KB, dropping the partial first line. After that:
   only the appended bytes, ending at the last newline; if more than 256 KB was added, jump to the tail again;
   if the file shrank, start over. Walk lines **newest first** and stop once last text, last tool call and last
   usage are found. Substring pre-check before any JSON parsing.
4. **Small queries.** Read-only, `busy_timeout` 0, statements finalized immediately (no held read lock, so the
   agent's checkpoints aren't blocked). Latest message by index, then only its parts. `substr()` on every text
   column so a huge tool output is never copied (`kilo.db` is 2 GB). On `SQLITE_BUSY` keep the old card.
5. **Process scan every 5 s**, reading only `/proc/<pid>/comm` until a name matches.
6. **Repaint only the pane** for the spinner (~4 fps, only while something is busy, skipped while a menu is
   open). A full `refresh_screen` would also blank the message row.

No threads, no inotify, nothing in the background. With the pane open and nothing changing, the cost is about
a dozen `stat` calls a second; closed, it is zero. Reopening the pane rescans, and "recent" is rebuilt from
file and session timestamps, since nothing was tracked meanwhile.

## Where the data comes from

| | Claude Code | OpenCode 2.x | Kilo Code |
|---|---|---|---|
| Files | `~/.claude/sessions/*.json`, `~/.claude/projects/<dir>/<id>.jsonl` | `~/.local/share/opencode/opencode.db`, `~/.local/state/opencode/latest/tui/tabs.json` | `~/.local/share/kilo/kilo.db`, `~/.local/state/kilo/session-turn/` |
| Tables | | `session_v2`, `session_message`, `session_part` | `session`, `message`, `part` |
| Open | session file + live pid (`procStart` guards pid reuse) | listed tab + live `opencode` process in the folder | live `.kilo` process in the folder, newest session there |
| Busy | `status: busy` | `time_busy` set and newer than `time_idle` | `session-turn/<sid>.<pid>` with a live pid |
| Needs you | `status: waiting`, `waitingFor` | `question` tool `running` | `question` tool `running` |
| Approval | exact: `permission prompt` + pending command | guess: tool `running` > 20 s, shown as "waiting on you?" | same guess |
| Stats | model, context tokens (last usage), uptime | model, tokens, cost | model, tokens, cost, lines +/- |

- Honor `CLAUDE_CONFIG_DIR`, `XDG_DATA_HOME`, `XDG_STATE_HOME`.
- Never open Claude's `*.key` files, any auth file, or OpenCode's `service.json`.
- Skip child (sub-agent) sessions (`parent_id`).
- Claude project folder name: derive from `cwd`, fall back to searching for `<sessionId>.jsonl`.
- These formats are internal to each tool. Anything missing or unexpected means a field is left blank or that
  source is skipped, never a crash.

## Modules

| File | Role |
|---|---|
| `agents.c/.h` | pure model: card struct, states, sort order, 5-minute expiry, "within project" test. No I/O |
| `agent_claude.c/.h` | pure parsers for session JSON and transcript lines (reuse `ai_json_get_string` / `ai_json_get_raw`, `ai.h`) plus the incremental file reader |
| `agent_db.c/.h` | OpenCode and Kilo queries (SQLite `json_extract` does the JSON work) |
| `agentwatch.c/.h` | `agents_tick()`: throttle, stat cache, process scan |
| `agentpane.c/.h` | drawing, keys, mouse |

All new sources and headers go in the Makefile's `SOURCES` / `HEADERS`.

## The pane
- **Alt+A**, Edit > Agents. Adds `KEY_ALT_A` (`term.h`/`term.c`) and `ACT_AGENTS` (`menu.c`, `run_action` in `velo.c`).
- Shares the AI chat's slot: same width rule as `aichat_width()` (hidden below 80 columns); opening one closes
  the other (chat history is kept).
- Order: needs you, busy, idle, then **recent** (closed within 5 minutes, dimmed). A Claude session that
  disappears moves to recent; on first open, recently written transcripts with no live session also count.
- Cards: tool and title, state, current tool or question, last comment, stats. Spinner when busy, amber when
  it needs you, colors from `options_chrome_sgr` per scheme.
- Keys: Up/Down select, Enter opens details (full last message and pending question) with `view_text`
  (`viewer.h`), Esc returns to the editor. Mouse: click selects, double-click opens details, wheel scrolls.
  Editor-only keys are swallowed while focused; Ctrl+Q, Ctrl+S, Ctrl+Z, F6/F7 fall through.

### Changes to existing code
- `text_w()` (`ui.c:241`) and `sidebar_width()` (`sidebar.c:378`) are the two outside users of
  `aichat_width()`; both must account for the agent pane too. Check word wrap, cursor, mouse and ghost-text
  math, which all go through `text_w()`.
- `refresh_screen` (`ui.c`) draws the pane next to `aichat_draw()`.
- `velo.c`: tick on the idle path beside `watch_tick()`, mouse and key routing, and one focus owner among
  file tree, chat and agents.

## Build order
Each step leaves velo working.

1. Model, Claude reader and tests.
2. Pane (layout, drawing, keys, mouse, spinner) showing Claude only.
3. `sqlitedyn`, `tooluse` hint, OpenCode reader.
4. Kilo reader.
5. README and CLAUDE.md.

## Limits
- Linux first. macOS gets Claude cards (no `/proc`, so OpenCode and Kilo are left out for now). Windows: not
  supported, menu item says so.
- A pane update waits while a prompt, modal or blocking AI request is open.
- With two OpenCode or Kilo windows in one folder, velo may not know which window owns which session.
- A hard-killed agent can leave "busy" behind; it is trusted only while the process is alive.

Later, not now: hooks/plugins for exact approval detection, files-touched list, "just finished" highlight.

## Verification
- New `tests/test_agents.c`, `tests/test_agent_claude.c`, `tests/test_agent_db.c`, added to `make test`.
  Fixtures are made up (never copied from real transcripts): busy, waiting on a question, waiting on approval,
  idle, closed; partial last line; truncated file; malformed JSON; both database schemas built in a temp
  directory (skipped if no libsqlite3).
- `make` stays warning-free with `-Wall -Wextra -std=c99`; `make test` passes.
