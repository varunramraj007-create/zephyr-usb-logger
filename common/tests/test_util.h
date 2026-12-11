/*
 * test_util.h - a tiny dependency-free test harness for the host-side tests.
 *
 * Usage: write `static void test_x(void) { CHECK(...); }`, then call
 * RUN(test_x) from main() and return TEST_SUMMARY().
 */
#ifndef TEST_UTIL_H
#define TEST_UTIL_H

#include <stdio.h>
#include <string.h>

static int test_failures;
static int test_checks;

#define CHECK(cond)                                                          \
	do {                                                                 \
		test_checks++;                                               \
		if (!(cond)) {                                               \
			test_failures++;                                     \
			fprintf(stderr, "  FAIL %s:%d: %s\n", __FILE__,      \
				__LINE__, #cond);                            \
		}                                                            \
	} while (0)

#define CHECK_EQ_U(a, b)                                                     \
	do {                                                                 \
		unsigned long long va_ = (unsigned long long)(a);            \
		unsigned long long vb_ = (unsigned long long)(b);            \
		test_checks++;                                               \
		if (va_ != vb_) {                                            \
			test_failures++;                                     \
			fprintf(stderr, "  FAIL %s:%d: %s == %s (%llu != %llu)\n", \
				__FILE__, __LINE__, #a, #b, va_, vb_);       \
		}                                                            \
	} while (0)

#define RUN(fn)                                                              \
	do {                                                                 \
		int before_ = test_failures;                                 \
		fn();                                                        \
		printf("%s %s\n", test_failures == before_ ? "ok  " : "FAIL", #fn); \
	} while (0)

#define TEST_SUMMARY()                                                       \
	(printf("%d checks, %d failures\n", test_checks, test_failures),    \
	 test_failures == 0 ? 0 : 1)

#endif /* TEST_UTIL_H */
