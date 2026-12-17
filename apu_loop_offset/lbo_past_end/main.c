// SPDX-License-Identifier: MIT
// Variant: LBO=EBO+1, smallest invalid offset
#define TEST_NAME "lbo_past_end"
#define TEST_LBO (TEST_EBO + 1)
#include "../common/apu_loop_test.c"
