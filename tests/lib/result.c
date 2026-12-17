#include <stdio.h>
#include "result.h"

enum { R_PASS, R_XFAIL, R_XPASS, R_FAIL, R_BLOCKED, R_KINDS };

static const char *kind_name[R_KINDS] = {
    "PASS", "XFAIL", "XPASS", "FAIL", "BLOCKED"
};

static int kind_count[R_KINDS];

void t_check(const char *name, int expected, int ok, const char *detail)
{
    int kind;

    if (expected == T_EXPECT_XFAIL) {
        kind = ok ? R_XPASS : R_XFAIL;
    } else {
        kind = ok ? R_PASS : R_FAIL;
    }

    kind_count[kind]++;

    printf("%-7s %s", kind_name[kind], name);
    if (detail && *detail) {
        printf("  [%s]", detail);
    }
    if (kind == R_XPASS) {
        printf("  [known defect not observed; expectation needs review]");
    }
    putchar('\n');
}

void t_blocked(const char *name, const char *reason)
{
    kind_count[R_BLOCKED]++;
    printf("%-7s %s  [%s]\n", kind_name[R_BLOCKED], name, reason);
}

int t_finish(const char *suite)
{
    int unexpected = kind_count[R_FAIL] + kind_count[R_XPASS];

    printf("\n%s: %d pass, %d xfail, %d xpass, %d fail, %d blocked\n",
           suite, kind_count[R_PASS], kind_count[R_XFAIL], kind_count[R_XPASS],
           kind_count[R_FAIL], kind_count[R_BLOCKED]);
    printf("result: %s\n", unexpected ? "FAIL" : "PASS");

    return unexpected ? 1 : 0;
}
