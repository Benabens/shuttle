/* Checks the harness itself: passing checks count, failing ones are caught. */
#include "harness.h"

TEST(passing_checks_are_counted)
{
    int before = h_checks;
    CHECK(1 + 1 == 2);
    CHECK_EQ(-3, -3);
    CHECK_EQ_U(0xffffffffu, 0xffffffffu);
    CHECK_STR("shuttle", "shuttle");
    CHECK_MEM("abc", "abc", 3);
    CHECK_EQ(h_checks - before, 5);
}

/* Run failing checks with stderr silenced, then undo their effect. */
static void failing_body(void)
{
    CHECK(0);
    CHECK_EQ(1, 2);
    CHECK_STR("a", "b");
    REQUIRE(0);
    CHECK(1); /* not reached */
}

TEST(failing_checks_are_detected)
{
    FILE *saved = stderr;
    FILE *null = fopen("/dev/null", "w");
    REQUIRE(null != NULL);
    int checks = h_checks, failures = h_failures;
    stderr = null;
    failing_body();
    stderr = saved;
    fclose(null);
    int new_failures = h_failures - failures;
    int new_checks = h_checks - checks;
    h_failures = failures;
    h_checks = checks;
    CHECK_EQ(new_failures, 4);
    CHECK_EQ(new_checks, 4);
}

int main(void)
{
    RUN(passing_checks_are_counted);
    RUN(failing_checks_are_detected);
    return HARNESS_DONE();
}
