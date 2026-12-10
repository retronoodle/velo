/* Unit tests for agents.c. Build and run with: make test */
#include <stdio.h>
#include <string.h>
#include "agents.h"

static int failures = 0;

#define CHECK(cond, name) do { \
    if (cond) printf("ok   %s\n", name); \
    else { printf("FAIL %s\n", name); failures++; } \
} while (0)

int main(void) {
    CHECK(agents_within("/p/velo", "/p/velo"), "within: same folder");
    CHECK(agents_within("/p/velo", "/p/velo/src"), "within: subfolder");
    CHECK(!agents_within("/p/velo", "/p/velo-old"), "within: sibling with the same prefix");
    CHECK(!agents_within("/p/velo", "/p"), "within: parent");
    CHECK(agents_within("/", "/p"), "within: filesystem root");

    Agent a[4];
    memset(a, 0, sizeof a);
    a[0].state = AS_RECENT; a[1].state = AS_IDLE; a[1].updated_ms = 5;
    a[2].state = AS_IDLE; a[2].updated_ms = 9; a[3].state = AS_NEEDS;
    strcpy(a[1].id, "old");
    strcpy(a[2].id, "new");
    agents_sort(a, 4);
    CHECK(a[0].state == AS_NEEDS && a[3].state == AS_RECENT, "sort: by state");
    CHECK(strcmp(a[1].id, "new") == 0, "sort: newest first within a state");

    a[3].closed_ms = 1000;
    CHECK(!agents_expired(&a[3], 1000 + AGENT_RECENT_MS), "recent: kept for five minutes");
    CHECK(agents_expired(&a[3], 1001 + AGENT_RECENT_MS), "recent: then expires");

    char s[64];
    agents_oneline(s, sizeof s, "## Done\n\n  **All** `tests`\tpass ");
    CHECK(strcmp(s, "Done All tests pass") == 0, "oneline: whitespace and markdown");
    agents_oneline(s, sizeof s, "a\x1b[31mred\x07 \xc2\x9bz");
    CHECK(strcmp(s, "a[31mred z") == 0, "oneline: control bytes dropped");
    agents_clean(s, sizeof s, "one\n\ttwo\x1b]0;x\x07\n");
    CHECK(strcmp(s, "one\n two]0;x\n") == 0, "clean: newlines kept, escapes dropped");
    agents_oneline(s, 4, "ab\xc3\xa9");
    CHECK(strcmp(s, "ab") == 0, "oneline: no half characters");

    agents_plain_line(s, sizeof s, "# rm -rf\n build/**  `pwd`\x1b");
    CHECK(strcmp(s, "# rm -rf build/** `pwd`") == 0, "plain line: commands kept as written");

    AgentSeen seen[2];
    memset(seen, 0, sizeof seen);
    CHECK(agents_closed_at(seen, 2, "x", 0, 100, 900) == 100, "closed: never seen open");
    CHECK(agents_closed_at(seen, 2, "a", 1, 100, 900) == 0, "closed: open");
    CHECK(agents_closed_at(seen, 2, "a", 0, 100, 1000) == 1000, "closed: aged from the close");
    CHECK(agents_closed_at(seen, 2, "a", 0, 100, 2000) == 1000, "closed: close time is kept");
    agents_closed_at(seen, 2, "b", 1, 0, 2000);
    agents_closed_at(seen, 2, "c", 1, 0, 2000);    /* replaces the closed "a" */
    CHECK(agents_closed_at(seen, 2, "b", 0, 100, 3000) == 3000 &&
          agents_closed_at(seen, 2, "c", 0, 100, 3000) == 3000, "closed: full table");

    agents_fmt_count(s, sizeof s, 950);
    CHECK(strcmp(s, "950") == 0, "count: small");
    agents_fmt_count(s, sizeof s, 84250);
    CHECK(strcmp(s, "84k") == 0, "count: thousands");
    agents_fmt_count(s, sizeof s, 1200000);
    CHECK(strcmp(s, "1.2M") == 0, "count: millions");
    agents_fmt_age(s, sizeof s, 31000);
    CHECK(strcmp(s, "31s") == 0, "age: seconds");
    agents_fmt_age(s, sizeof s, 12 * 60000);
    CHECK(strcmp(s, "12m") == 0, "age: minutes");
    agents_fmt_age(s, sizeof s, -5);
    CHECK(strcmp(s, "0s") == 0, "age: never negative");

    if (failures) printf("%d test(s) failed\n", failures);
    return failures ? 1 : 0;
}
