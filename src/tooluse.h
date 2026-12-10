/* Checks whether the optional external tools (git, gh, curl, clipboard helpers) are installed,
   and gives a one-line, OS-specific install hint when one is missing. No process is spawned.
   Unit tests in tests/test_tooluse.c (make test). */
#ifndef TOOLUSE_H
#define TOOLUSE_H

typedef enum { TOOL_GIT, TOOL_GH, TOOL_CURL, TOOL_CLIP, TOOL_SQLITE } ToolId;

/* Returns 1 when the named program is on PATH (an executable file). */
int tool_exists(const char *name);

/* One-line notice for a missing tool, e.g. "git not found. Install: sudo apt install git".
   Chosen at compile time for Windows, macOS or Linux. Static text, never NULL. */
const char *tool_hint(ToolId id);

/* Returns 1 on Linux when none of wl-paste, xclip or xsel is installed (system paste is
   unavailable). Always 0 on other systems. */
int tool_clip_helper_missing(void);

#endif
