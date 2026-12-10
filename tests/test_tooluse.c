/* Unit tests for tooluse.c: PATH lookup and install hints. Run with make test. */
#ifndef _WIN32
    #define _POSIX_C_SOURCE 200809L   /* setenv under -std=c99 */
#endif
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "tooluse.h"

static int failures = 0;

#define CHECK(cond) do { if (!(cond)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); failures++; } } while (0)

int main(void) {
    /* Hints are non-empty, and name the tool they are for */
    CHECK(strstr(tool_hint(TOOL_GIT), "git") != NULL);
    CHECK(strstr(tool_hint(TOOL_GH), "gh") != NULL);
    CHECK(strstr(tool_hint(TOOL_CURL), "curl") != NULL);
    CHECK(tool_hint(TOOL_CLIP)[0] != '\0');

    /* A program that cannot exist is reported missing; NULL and empty are missing too */
    CHECK(!tool_exists("velo-no-such-tool-xyz"));
    CHECK(!tool_exists(NULL));
    CHECK(!tool_exists(""));

#ifndef _WIN32
    /* sh is on every POSIX system: found through PATH */
    CHECK(tool_exists("sh"));

    /* With PATH emptied, nothing is found */
    const char *saved = getenv("PATH");
    char *copy = saved ? strdup(saved) : NULL;
    setenv("PATH", "/nonexistent-velo-dir", 1);
    CHECK(!tool_exists("sh"));
    if (copy) { setenv("PATH", copy, 1); free(copy); }
#endif

    if (failures == 0) printf("test_tooluse: all passed\n");
    return failures ? 1 : 0;
}
