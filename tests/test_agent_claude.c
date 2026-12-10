/* Unit tests for agent_claude.c, with made-up session data. Build and run with: make test */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "agent_claude.h"

static int failures = 0;

#define CHECK(cond, name) do { \
    if (cond) printf("ok   %s\n", name); \
    else { printf("FAIL %s\n", name); failures++; } \
} while (0)

#define PROMPT \
    "{\"type\":\"user\",\"cwd\":\"/p/app\",\"message\":{\"role\":\"user\",\"content\":\"fix the bug\"}}\n"
#define REPLY \
    "{\"type\":\"assistant\",\"cwd\":\"/p/app\",\"message\":{\"model\":\"claude-test-1\",\"content\":" \
    "[{\"type\":\"text\",\"text\":\"Looking now.\"}],\"usage\":{\"input_tokens\":5," \
    "\"cache_read_input_tokens\":100,\"cache_creation_input_tokens\":20,\"output_tokens\":9}}}\n"
#define ASK \
    "{\"type\":\"assistant\",\"message\":{\"content\":[{\"type\":\"tool_use\",\"id\":\"t1\"," \
    "\"name\":\"AskUserQuestion\",\"input\":{\"questions\":[{\"question\":\"Which way?\"}]}}]}}\n"
#define ANSWER \
    "{\"type\":\"user\",\"message\":{\"content\":[{\"type\":\"tool_result\",\"tool_use_id\":\"t1\"," \
    "\"content\":\"left\"}]}}\n"
#define BASH \
    "{\"type\":\"assistant\",\"message\":{\"content\":[{\"type\":\"tool_use\",\"id\":\"t2\"," \
    "\"name\":\"Bash\",\"input\":{\"command\":\"make test\"}}]}}\n"
#define NOISE \
    "{\"type\":\"user\",\"isMeta\":true,\"message\":{\"content\":\"meta note\"}}\n" \
    "{\"type\":\"user\",\"message\":{\"content\":\"<command-name>/x</command-name>\"}}\n" \
    "{\"type\":\"assistant\",\"isSidechain\":true,\"message\":{\"content\":" \
    "[{\"type\":\"text\",\"text\":\"sub-agent chatter\"}]}}\n" \
    "not json at all \"type\":\"user\"\n" \
    "{\"type\":\"ai-title\",\"aiTitle\":\"Fix a bug\"}\n"

static void scan(ClaudeTail *t, const char *text) {
    int len = (int)strlen(text);
    char *copy = malloc((size_t)len + 1);
    memcpy(copy, text, (size_t)len + 1);
    claude_scan(t, copy, len);
    free(copy);
}

static void append(const char *path, const char *mode, const char *text) {
    FILE *fp = fopen(path, mode);
    if (!fp) return;
    fputs(text, fp);
    fclose(fp);
}

int main(void) {
    ClaudeSession s;
    CHECK(claude_parse_session("{\"pid\":42,\"sessionId\":\"abc\",\"cwd\":\"/p/app\","
                               "\"status\":\"waiting\",\"waitingFor\":\"permission prompt\","
                               "\"procStart\":\"99\",\"startedAt\":1796916019902}", &s),
          "session: parsed");
    CHECK(s.pid == 42 && strcmp(s.status, "waiting") == 0 &&
          strcmp(s.waiting, "permission prompt") == 0, "session: fields");
    CHECK(s.started_ms == 1796916019902LL, "session: millisecond times");
    CHECK(!claude_parse_session("{\"pid\":42}", &s), "session: incomplete");
    CHECK(!claude_parse_session("{garbage", &s), "session: malformed");

    static ClaudeTail t;
    scan(&t, PROMPT REPLY NOISE ASK);
    CHECK(strcmp(t.said, "Looking now.") == 0, "tail: last reply, not the sub-agent's");
    CHECK(strcmp(t.asked, "fix the bug") == 0, "tail: last typed prompt, not harness notes");
    CHECK(t.ctx == 125, "tail: context size");
    CHECK(strcmp(t.title, "Fix a bug") == 0 && strcmp(t.cwd, "/p/app") == 0, "tail: title, cwd");
    CHECK(strcmp(t.model, "claude-test-1") == 0, "tail: model");
    CHECK(t.tool_pending && strcmp(t.question, "Which way?") == 0, "tail: pending question");

    scan(&t, ANSWER);
    CHECK(!t.tool_pending, "tail: a later result clears pending");
    CHECK(strcmp(t.said, "Looking now.") == 0, "tail: older fields are kept");

    scan(&t, BASH);
    CHECK(t.tool_pending && strcmp(t.tool_arg, "make test") == 0 && !t.question[0],
          "tail: pending command replaces the question");

    memset(&t, 0, sizeof t);
    scan(&t, ASK ANSWER);
    CHECK(!t.tool_pending, "tail: answered in the same block");

    const char *path = "test_agent_claude.tmp";
    ClaudeFollow f = {0};
    memset(&t, 0, sizeof t);
    append(path, "wb", PROMPT);
    append(path, "ab", "{\"type\":\"assistant\",\"message\":{\"content\":[{\"type\":\"te");
    CHECK(claude_follow(path, &f, &t) == 1 && !t.said[0], "follow: half a line is left");
    CHECK(f.offset == (long long)strlen(PROMPT), "follow: offset stops at a line end");
    CHECK(claude_follow(path, &f, &t) == 0, "follow: unchanged file is not reread");
    append(path, "ab", "xt\",\"text\":\"Done.\"}]}}\n");
    CHECK(claude_follow(path, &f, &t) == 1 && strcmp(t.said, "Done.") == 0,
          "follow: the finished line is read");

    /* A line longer than the read limit, then a normal one */
    FILE *fp = fopen(path, "ab");
    for (int i = 0; fp && i < CLAUDE_TAIL_MAX + 1000; i++) fputc('x', fp);
    if (fp) fclose(fp);
    append(path, "ab", "\n" BASH);
    CHECK(claude_follow(path, &f, &t) == 1 && strcmp(t.tool, "Bash") == 0,
          "follow: only the tail of a big addition");

    append(path, "wb", REPLY);
    CHECK(claude_follow(path, &f, &t) == 1 && !t.tool[0] &&
          strcmp(t.said, "Looking now.") == 0, "follow: a shorter file starts over");
    remove(path);
    CHECK(claude_follow(path, &f, &t) == -1, "follow: missing file");

    if (failures) printf("%d test(s) failed\n", failures);
    return failures ? 1 : 0;
}
