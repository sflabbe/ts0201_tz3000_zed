/*
 * result.h - result vocabulary for the F01 host regression tests.
 *
 * Every case records one of:
 *   PASS    the expected correct behaviour was observed
 *   XFAIL   the expected known defect was reproduced
 *   XPASS   the expected known defect did NOT occur (behaviour changed)
 *   FAIL    an expected correct behaviour did not occur
 *   BLOCKED the case needs something this host harness cannot provide
 *
 * XPASS and FAIL are "unexpected" results and make the suite exit non-zero.
 */
#ifndef TESTS_LIB_RESULT_H
#define TESTS_LIB_RESULT_H

#define T_EXPECT_PASS   0
#define T_EXPECT_XFAIL  1

/* expected: T_EXPECT_PASS or T_EXPECT_XFAIL. ok: 1 - behaviour observed, 0 - not. */
void t_check(const char *name, int expected, int ok, const char *detail);

/* Case that cannot be decided on the host; reason is mandatory. */
void t_blocked(const char *name, const char *reason);

/* Prints the counters and "result: PASS|FAIL"; returns the process exit status. */
int t_finish(const char *suite);

#endif /* TESTS_LIB_RESULT_H */
