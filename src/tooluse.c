/* Checks whether the optional external tools are installed, and gives install hints. */
#ifndef _WIN32
    #define _POSIX_C_SOURCE 200809L   /* stat, access under -std=c99 */
#endif

#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#ifdef _WIN32
    #include <windows.h>
#else
    #include <sys/stat.h>
    #include <unistd.h>
#endif

#include "tooluse.h"

int tool_exists(const char *name) {
    if (!name || !*name) return 0;
#ifdef _WIN32
    char found[MAX_PATH];
    DWORD n = SearchPathA(NULL, name, ".exe", sizeof found, found, NULL);
    return n > 0 && n < sizeof found;
#else
    const char *path = getenv("PATH");
    if (!path || !*path) return 0;
    char dir[4096], full[4200];
    while (*path) {
        size_t n = strcspn(path, ":");
        if (n == 0) {
            strcpy(dir, ".");   /* empty PATH entry means the current folder */
        } else if (n < sizeof dir) {
            memcpy(dir, path, n);
            dir[n] = '\0';
        } else {
            dir[0] = '\0';
        }
        if (dir[0] && snprintf(full, sizeof full, "%s/%s", dir, name) < (int)sizeof full) {
            struct stat st;
            if (stat(full, &st) == 0 && S_ISREG(st.st_mode) && access(full, X_OK) == 0) return 1;
        }
        path += n;
        if (*path == ':') path++;
    }
    return 0;
#endif
}

const char *tool_hint(ToolId id) {
#ifdef _WIN32
    switch (id) {
    case TOOL_GIT:  return "git not found. Install: winget install Git.Git";
    case TOOL_GH:   return "gh not found. Install: winget install GitHub.cli";
    case TOOL_CURL: return "curl not found. Install: winget install cURL.cURL";
    case TOOL_CLIP: return "No clipboard tool needed on Windows.";
    case TOOL_SQLITE: return "The agent pane isn't supported on Windows.";
    }
#elif defined(__APPLE__)
    switch (id) {
    case TOOL_GIT:  return "git not found. Install: brew install git";
    case TOOL_GH:   return "gh not found. Install: brew install gh";
    case TOOL_CURL: return "curl not found. Install: brew install curl";
    case TOOL_CLIP: return "No clipboard tool needed on macOS.";
    case TOOL_SQLITE: return "SQLite not found. Install: brew install sqlite";
    }
#else
    switch (id) {
    case TOOL_GIT:  return "git not found. Install: sudo apt install git";
    case TOOL_GH:   return "gh not found. See https://cli.github.com";
    case TOOL_CURL: return "curl not found. Install: sudo apt install curl";
    case TOOL_CLIP: return "No clipboard tool. Install wl-clipboard or xclip";
    case TOOL_SQLITE: return "SQLite not found. Install: sudo apt install libsqlite3-0";
    }
#endif
    return "External tool not found.";
}

int tool_clip_helper_missing(void) {
#if defined(__linux__)
    return !tool_exists("wl-paste") && !tool_exists("xclip") && !tool_exists("xsel");
#else
    return 0;
#endif
}
