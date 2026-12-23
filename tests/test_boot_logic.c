#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "rlp_version.h"
#include "system_manager/boot_logic.h"

static rlp_boot_gate_input_t healthy_gate_input(void) {
    rlp_boot_gate_input_t in = {
        .flash_ok        = true,
        .partitions_ok   = true,
        .fw_image_ok     = true,
        .hw_compat_ok    = true,
        .nvs_ok          = true,
        .free_heap_bytes = RLP_BOOT_MIN_HEAP_BYTES,
    };
    return in;
}

static void test_gate_single_failures_and_heap_boundary(void) {
    char reason[64];
    rlp_boot_gate_input_t in = healthy_gate_input();

    /* Exact heap boundary: 32768 passes, 32767 fails */
    assert(RLP_BOOT_MIN_HEAP_BYTES == 32768U);
    reason[0] = '\0';
    assert(rlp_boot_gate_eval(&in, reason, sizeof(reason)) == true);

    in = healthy_gate_input();
    in.free_heap_bytes = 32767U;
    assert(rlp_boot_gate_eval(&in, reason, sizeof(reason)) == false);
    assert(strcmp(reason, "Critical low heap") == 0);

    in = healthy_gate_input();
    in.free_heap_bytes = 0U;
    assert(rlp_boot_gate_eval(&in, reason, sizeof(reason)) == false);
    assert(strcmp(reason, "Critical low heap") == 0);

    /* Each individual critical flag failure */
    in = healthy_gate_input();
    in.flash_ok = false;
    assert(rlp_boot_gate_eval(&in, reason, sizeof(reason)) == false);
    assert(strcmp(reason, "Flash too small") == 0);

    in = healthy_gate_input();
    in.partitions_ok = false;
    assert(rlp_boot_gate_eval(&in, reason, sizeof(reason)) == false);
    assert(strcmp(reason, "Partition table invalid") == 0);

    in = healthy_gate_input();
    in.fw_image_ok = false;
    assert(rlp_boot_gate_eval(&in, reason, sizeof(reason)) == false);
    assert(strcmp(reason, "App image invalid") == 0);

    in = healthy_gate_input();
    in.hw_compat_ok = false;
    assert(rlp_boot_gate_eval(&in, reason, sizeof(reason)) == false);
    assert(strcmp(reason, "HW compat mismatch") == 0);

    in = healthy_gate_input();
    in.nvs_ok = false;
    assert(rlp_boot_gate_eval(&in, reason, sizeof(reason)) == false);
    assert(strcmp(reason, "NVS init failed") == 0);

    /* NULL input and NULL/zero-length reason buffer */
    assert(rlp_boot_gate_eval(NULL, reason, sizeof(reason)) == false);
    assert(strcmp(reason, "Missing gate input") == 0);
    assert(rlp_boot_gate_eval(NULL, NULL, 0) == false);
    assert(rlp_boot_gate_eval(&in, NULL, 0) == false);

    printf("  PASS test_gate_single_failures_and_heap_boundary\n");
}

static void test_gate_check_order(void) {
    char reason[64];
    rlp_boot_gate_input_t in = {0};

    /* Flip fields to true one by one to prove exact evaluation order */
    assert(!rlp_boot_gate_eval(&in, reason, sizeof(reason)));
    assert(strcmp(reason, "Flash too small") == 0);

    in.flash_ok = true;
    assert(!rlp_boot_gate_eval(&in, reason, sizeof(reason)));
    assert(strcmp(reason, "Partition table invalid") == 0);

    in.partitions_ok = true;
    assert(!rlp_boot_gate_eval(&in, reason, sizeof(reason)));
    assert(strcmp(reason, "App image invalid") == 0);

    in.fw_image_ok = true;
    assert(!rlp_boot_gate_eval(&in, reason, sizeof(reason)));
    assert(strcmp(reason, "HW compat mismatch") == 0);

    in.hw_compat_ok = true;
    assert(!rlp_boot_gate_eval(&in, reason, sizeof(reason)));
    assert(strcmp(reason, "NVS init failed") == 0);

    in.nvs_ok = true;
    in.free_heap_bytes = 32767U;
    assert(!rlp_boot_gate_eval(&in, reason, sizeof(reason)));
    assert(strcmp(reason, "Critical low heap") == 0);

    in.free_heap_bytes = 32768U;
    assert(rlp_boot_gate_eval(&in, reason, sizeof(reason)));

    printf("  PASS test_gate_check_order\n");
}

static void test_mode_choice_crash_counts_and_overrides(void) {
    assert(RLP_MAX_BOOT_FAILURES == 3);

    /* Crash counts 0..4 with no overrides */
    assert(rlp_boot_choose_mode(false, false, false, 0) == RLP_BOOT_MODE_NORMAL);
    assert(rlp_boot_choose_mode(false, false, false, 1) == RLP_BOOT_MODE_NORMAL);
    assert(rlp_boot_choose_mode(false, false, false, 2) == RLP_BOOT_MODE_SAFE_MODE);
    assert(rlp_boot_choose_mode(false, false, false, 3) == RLP_BOOT_MODE_RECOVERY);
    assert(rlp_boot_choose_mode(false, false, false, 4) == RLP_BOOT_MODE_RECOVERY);

    /* Helper predicates agree */
    assert(!rlp_boot_should_enter_recovery(false, false, 2));
    assert(rlp_boot_should_enter_recovery(false, false, 3));
    assert(rlp_boot_should_enter_recovery(false, false, 4));
    assert(!rlp_boot_should_enter_safe_mode(false, 0));
    assert(!rlp_boot_should_enter_safe_mode(false, 1));
    assert(rlp_boot_should_enter_safe_mode(false, 2));
    assert(!rlp_boot_should_enter_safe_mode(false, 3));

    /* Requested safe mode yields SAFE_MODE for counts 0..2, RECOVERY for >=3 */
    assert(rlp_boot_choose_mode(false, false, true, 0) == RLP_BOOT_MODE_SAFE_MODE);
    assert(rlp_boot_choose_mode(false, false, true, 1) == RLP_BOOT_MODE_SAFE_MODE);
    assert(rlp_boot_choose_mode(false, false, true, 2) == RLP_BOOT_MODE_SAFE_MODE);
    assert(rlp_boot_choose_mode(false, false, true, 3) == RLP_BOOT_MODE_RECOVERY);
    assert(rlp_boot_choose_mode(false, false, true, 4) == RLP_BOOT_MODE_RECOVERY);

    /* Button override and diagnostic failure always force RECOVERY */
    for (uint32_t fails = 0; fails <= 4; fails++) {
        assert(rlp_boot_choose_mode(true, false, false, fails) == RLP_BOOT_MODE_RECOVERY);
        assert(rlp_boot_choose_mode(true, false, true, fails) == RLP_BOOT_MODE_RECOVERY);
        assert(rlp_boot_choose_mode(false, true, false, fails) == RLP_BOOT_MODE_RECOVERY);
        assert(rlp_boot_choose_mode(false, true, true, fails) == RLP_BOOT_MODE_RECOVERY);
    }

    printf("  PASS test_mode_choice_crash_counts_and_overrides\n");
}

static void test_load_outcome_and_pending_verify_counting(void) {
    uint32_t fails = 0;
    uint8_t last_res = RLP_BOOT_RES_UNKNOWN;
    char reason[64] = {0};

    /* Normal power-on/SW restart without pending_verify does not increment */
    rlp_boot_apply_load_outcome(&fails, &last_res, reason, sizeof(reason), false, false);
    assert(fails == 0 && last_res == RLP_BOOT_RES_UNKNOWN && reason[0] == '\0');

    /* Pending-verify with UNKNOWN last result increments once, preserves result/reason */
    rlp_boot_apply_load_outcome(&fails, &last_res, reason, sizeof(reason), false, true);
    assert(fails == 1 && last_res == RLP_BOOT_RES_UNKNOWN && reason[0] == '\0');

    /* Pending-verify with non-UNKNOWN last result does not increment */
    last_res = RLP_BOOT_RES_OK;
    rlp_boot_apply_load_outcome(&fails, &last_res, reason, sizeof(reason), false, true);
    assert(fails == 1 && last_res == RLP_BOOT_RES_OK);

    last_res = RLP_BOOT_RES_HEALTH_FAIL;
    rlp_boot_apply_load_outcome(&fails, &last_res, reason, sizeof(reason), false, true);
    assert(fails == 1 && last_res == RLP_BOOT_RES_HEALTH_FAIL);

    /* Consecutive crash resets increment, mark CRASH_RESET, and format reason */
    fails = 0;
    last_res = RLP_BOOT_RES_OK;
    reason[0] = '\0';

    rlp_boot_apply_load_outcome(&fails, &last_res, reason, sizeof(reason), true, false);
    assert(fails == 1 && last_res == RLP_BOOT_RES_CRASH_RESET);
    assert(strcmp(reason, "Crash/WDT reset loop (1)") == 0);
    assert(rlp_boot_choose_mode(false, false, false, fails) == RLP_BOOT_MODE_NORMAL);

    rlp_boot_apply_load_outcome(&fails, &last_res, reason, sizeof(reason), true, true);
    assert(fails == 2 && last_res == RLP_BOOT_RES_CRASH_RESET);
    assert(strcmp(reason, "Crash/WDT reset loop (2)") == 0);
    assert(rlp_boot_choose_mode(false, false, false, fails) == RLP_BOOT_MODE_SAFE_MODE);

    rlp_boot_apply_load_outcome(&fails, &last_res, reason, sizeof(reason), true, false);
    assert(fails == 3 && last_res == RLP_BOOT_RES_CRASH_RESET);
    assert(strcmp(reason, "Crash/WDT reset loop (3)") == 0);
    assert(rlp_boot_choose_mode(false, false, false, fails) == RLP_BOOT_MODE_RECOVERY);

    /* NULL safety */
    rlp_boot_apply_load_outcome(NULL, &last_res, reason, sizeof(reason), true, false);
    rlp_boot_apply_load_outcome(&fails, NULL, reason, sizeof(reason), true, false);
    rlp_boot_apply_load_outcome(&fails, &last_res, NULL, 0, true, false);
    assert(fails == 4);

    printf("  PASS test_load_outcome_and_pending_verify_counting\n");
}

int main(void) {
    printf("=== OverSeer Boot Logic Unit Tests ===\n");
    test_gate_single_failures_and_heap_boundary();
    test_gate_check_order();
    test_mode_choice_crash_counts_and_overrides();
    test_load_outcome_and_pending_verify_counting();
    printf("ALL BOOT LOGIC UNIT TESTS PASSED!\n");
    return 0;
}
