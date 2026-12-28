/*
 * hbfstimeprobe.c - Probe HBFS timestamp conversion
 *
 * Tests mv_hbfs_epoch function with known values.
 */

#include <stdio.h>
#include <stdint.h>

#include "../../ports/gnu/make/mv_hbfs_time.h"

/* Test cases:
 * 2000 Jan 1 = 946684800
 * 2000 Feb 29 = 951782400 (leap day)
 * Invalid Feb 30
 * Unset zero
 * Overflow year > 2038
 */

int main(void)
{
    i32 result;
    u32 test_cases[] = {
        /* 2000 Jan 1 00:00:00 */
        (0 << 25) | (1 << 21) | (1 << 16) | (0 << 11) | (0 << 5) | (0 << 0),
        /* 2000 Feb 29 00:00:00 */
        (0 << 25) | (2 << 21) | (29 << 16) | (0 << 11) | (0 << 5) | (0 << 0),
        /* Invalid Feb 30 */
        (0 << 25) | (2 << 21) | (30 << 16) | (0 << 11) | (0 << 5) | (0 << 0),
        /* Unset zero */
        0,
        /* Overflow year > 2038 */
        (39 << 25) | (1 << 21) | (1 << 16) | (0 << 11) | (0 << 5) | (0 << 0)
    };

    int num_tests = sizeof(test_cases) / sizeof(test_cases[0]);
    int passed = 0;

    /* Test valid cases */
    if (mv_hbfs_epoch(test_cases[0], &result) == 0 && result == 946684800)
        passed++;

    if (mv_hbfs_epoch(test_cases[1], &result) == 0 && result == 951782400)
        passed++;

    /* Test invalid cases */
    if (mv_hbfs_epoch(test_cases[2], &result) == -1)
        passed++;

    if (mv_hbfs_epoch(test_cases[3], &result) == -1)
        passed++;

    if (mv_hbfs_epoch(test_cases[4], &result) == -1)
        passed++;

    if (passed == num_tests)
    {
        printf("MV_HBFS_TIME_PROBE_OK\n");
        return 0;
    }
    else
    {
        printf("MV_HBFS_TIME_PROBE_FAIL\n");
        return 1;
    }
}
