#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "rlp_version.h"
#include "configuration_manager/config_logic.h"
#include "update_manager/ota_txn_logic.h"
#include "update_manager/version_logic.h"

static void test_semver_parse_and_compare(void) {
    rlp_semver_t a, b, c;
    assert(rlp_semver_parse("1.0.0-p1", &a));
    assert(a.major == 1 && a.minor == 0 && a.patch == 0 && strcmp(a.prerelease, "p1") == 0);
    assert(rlp_semver_parse("v1.0.0", &b));
    assert(rlp_semver_compare(&a, &b) < 0); /* prerelease < release */
    assert(rlp_semver_parse("1.2.3", &c));
    assert(rlp_semver_compare(&b, &c) < 0);
    assert(rlp_semver_compare(&c, &b) > 0);
    assert(!rlp_semver_parse("bad", &a));
    assert(!rlp_semver_parse("1.2", &a));
    assert(!rlp_semver_parse("99999.0.0", &a));
    printf("  PASS test_semver_parse_and_compare\n");
}

static void test_compatibility_and_update_eligibility(void) {
    rlp_fw_meta_t cur = {
        .version = "1.0.0-p1", .build_number = 100, .hw_id = "ESP32-2432S024R",
        .channel = "dev", .min_bootloader_major = 1
    };
    rlp_fw_meta_t good = {
        .version = "1.1.0", .build_number = 110, .hw_id = "ESP32-2432S024R",
        .channel = "stable", .min_bootloader_major = 1
    };
    rlp_fw_meta_t bad_hw = good;
    strcpy(bad_hw.hw_id, "ESP32-2432S028R");
    rlp_fw_meta_t bad_bl = good;
    bad_bl.min_bootloader_major = 2;
    rlp_fw_meta_t downgrade = good;
    strcpy(downgrade.version, "0.9.0");

    assert(rlp_check_update_eligible(&cur, &good, "ESP32-2432S024R", 1) == RLP_COMPAT_OK);
    assert(rlp_check_update_eligible(&cur, &bad_hw, "ESP32-2432S024R", 1) == RLP_COMPAT_ERR_HW_MISMATCH);
    assert(rlp_check_update_eligible(&cur, &bad_bl, "ESP32-2432S024R", 1) == RLP_COMPAT_ERR_BOOTLOADER_OLD);
    assert(rlp_check_update_eligible(&cur, &downgrade, "ESP32-2432S024R", 1) == RLP_COMPAT_ERR_DOWNGRADE);
    printf("  PASS test_compatibility_and_update_eligibility\n");
}

static void test_config_crc_sanitize_and_migration(void) {
    rlp_config_t cfg;
    rlp_cfg_set_defaults(&cfg);
    assert(rlp_cfg_validate(&cfg));
    assert(cfg.magic == RLP_CFG_MAGIC_V4 && cfg.schema_ver == 4);
    assert(strcmp(cfg.repo_owner, RLP_DEFAULT_REPO_OWNER) == 0 && strcmp(cfg.repo_name, RLP_DEFAULT_REPO_NAME) == 0);
    assert(cfg.auto_check_updates == 0);

    /* Corrupt single byte -> validation must fail */
    cfg.brightness = 201;
    assert(!rlp_cfg_validate(&cfg));

    /* Seal again -> valid */
    rlp_cfg_seal(&cfg);
    assert(rlp_cfg_validate(&cfg));

    /* Legacy RLPhantom24 repo must force auto_check_updates off */
    strcpy(cfg.repo_owner, "example");
    strcpy(cfg.repo_name, "RLPhantom24");
    cfg.auto_check_updates = 1;
    assert(rlp_cfg_sanitize(&cfg));
    assert(cfg.auto_check_updates == 0);

    /* Out-of-bounds clamp */
    cfg.brightness = 5;
    cfg.rotation = 9;
    cfg.device_name[0] = '\0';
    assert(rlp_cfg_sanitize(&cfg));
    assert(cfg.brightness == 25);
    assert(cfg.rotation == 1);
    assert(strcmp(cfg.device_name, "OverSeer") == 0);
    assert(rlp_cfg_validate(&cfg));

    /* Bad magic resets cleanly */
    cfg.magic = 0xDEADBEEF;
    assert(!rlp_cfg_validate(&cfg));
    assert(rlp_cfg_sanitize(&cfg));
    assert(rlp_cfg_validate(&cfg));

    /* v3 -> v4 lossless migration */
    rlp_config_v3_t v3;
    memset(&v3, 0, sizeof(v3));
    v3.magic = RLP_CFG_MAGIC_V3;
    v3.schema_ver = 3;
    strcpy(v3.device_name, "RL Phantom 2.4");
    v3.brightness = 180;
    v3.rotation = 1;
    strcpy(v3.repo_owner, "example");
    strcpy(v3.repo_name, "rlp-test");
    strcpy(v3.repo_branch, "main");
    strcpy(v3.release_channel, "stable");
    v3.check_interval_min = 60;
    v3.saved_net_count = 1;
    strcpy(v3.saved_nets[0].ssid, "TestNet");
    strcpy(v3.saved_nets[0].password, "Pass1234");
    v3.theme_bg = 0x05080D; v3.theme_surface = 0x0E1621;
    v3.theme_accent = 0x22D3EE; v3.theme_text = 0xF8FAFC;
    v3.crc32 = rlp_crc32_compute(&v3, offsetof(rlp_config_v3_t, crc32));

    rlp_config_t migrated;
    assert(rlp_cfg_migrate_v3(&v3, &migrated));
    assert(rlp_cfg_validate(&migrated));
    assert(migrated.brightness == 180);
    assert(strcmp(migrated.saved_nets[0].ssid, "TestNet") == 0);
    assert(migrated.ui_big_mode == 0 && migrated.web_ui_enabled == 1);
    printf("  PASS test_config_crc_sanitize_and_migration\n");
}

static void test_ota_txn_lifecycle_and_recovery(void) {
    /* Valid full transition sequence */
    assert(rlp_txn_transition_allowed(RLP_TXN_IDLE, RLP_TXN_REQUESTED));
    assert(rlp_txn_transition_allowed(RLP_TXN_REQUESTED, RLP_TXN_DOWNLOADING));
    assert(rlp_txn_transition_allowed(RLP_TXN_DOWNLOADING, RLP_TXN_DOWNLOADED));
    assert(rlp_txn_transition_allowed(RLP_TXN_DOWNLOADED, RLP_TXN_HASH_VERIFIED));
    assert(rlp_txn_transition_allowed(RLP_TXN_HASH_VERIFIED, RLP_TXN_SIGNATURE_VERIFIED));
    assert(rlp_txn_transition_allowed(RLP_TXN_SIGNATURE_VERIFIED, RLP_TXN_READY_TO_INSTALL));
    assert(rlp_txn_transition_allowed(RLP_TXN_READY_TO_INSTALL, RLP_TXN_INSTALLING));
    assert(rlp_txn_transition_allowed(RLP_TXN_INSTALLING, RLP_TXN_PENDING_VERIFY));
    assert(rlp_txn_transition_allowed(RLP_TXN_PENDING_VERIFY, RLP_TXN_HEALTH_CHECK));
    assert(rlp_txn_transition_allowed(RLP_TXN_HEALTH_CHECK, RLP_TXN_COMMITTED));

    /* Invalid skips MUST be rejected */
    assert(!rlp_txn_transition_allowed(RLP_TXN_IDLE, RLP_TXN_INSTALLING));
    assert(!rlp_txn_transition_allowed(RLP_TXN_DOWNLOADED, RLP_TXN_INSTALLING));
    assert(!rlp_txn_transition_allowed(RLP_TXN_HASH_VERIFIED, RLP_TXN_COMMITTED));
    assert(!rlp_txn_transition_allowed(RLP_TXN_COMMITTED, RLP_TXN_ABORTED));

    /* CRC32 corruption detection */
    rlp_ota_txn_t t;
    memset(&t, 0, sizeof(t));
    t.state = RLP_TXN_DOWNLOADING;
    strcpy(t.target_version, "2.1.0");
    rlp_txn_seal(&t);
    assert(rlp_txn_validate(&t));
    t.bytes_written = 123;
    assert(!rlp_txn_validate(&t));
    rlp_txn_seal(&t);
    assert(rlp_txn_validate(&t));

    /* Simulated power loss during download/install -> ABORTED */
    assert(rlp_txn_recover(&t, false));
    assert(t.state == RLP_TXN_ABORTED && rlp_txn_validate(&t));

    /* Simulated bootloader rollback after PENDING_VERIFY -> ROLLED_BACK */
    t.state = RLP_TXN_PENDING_VERIFY;
    rlp_txn_seal(&t);
    assert(!rlp_txn_recover(&t, true));  /* Still pending verify — keep state */
    assert(rlp_txn_recover(&t, false));  /* Bootloader reverted — mark ROLLED_BACK */
    assert(t.state == RLP_TXN_ROLLED_BACK && rlp_txn_validate(&t));

    /* HEALTH_CHECK reverted -> ROLLED_BACK */
    t.state = RLP_TXN_HEALTH_CHECK;
    rlp_txn_seal(&t);
    assert(rlp_txn_recover(&t, false));
    assert(t.state == RLP_TXN_ROLLED_BACK);
    printf("  PASS test_ota_txn_lifecycle_and_recovery\n");
}

static void test_txn_transition_matrix(void) {
    static const bool expected[13][13] = {
        /*     IDLE REQUESTED DOWNLOADING DOWNLOADED HASH_VERIFIED SIGNATURE_VERIFIED READY_TO_INSTALL INSTALLING PENDING_VERIFY HEALTH_CHECK COMMITTED ABORTED ROLLED_BACK */
        /* IDLE */         {false, true, false, false, false, false, false, false, false, false, false, false, false},
        /* REQUESTED */    {false, false, true, false, false, false, false, false, false, false, false, true, false},
        /* DOWNLOADING */  {false, false, false, true, false, false, false, false, false, false, false, true, false},
        /* DOWNLOADED */   {false, false, false, false, true, false, false, false, false, false, false, true, false},
        /* HASH_VERIFIED */{false, false, false, false, false, true, false, false, false, false, false, true, false},
        /* SIGNATURE_VERIFIED */{false, false, false, false, false, false, true, false, false, false, false, true, false},
        /* READY_TO_INSTALL */{false, false, false, false, false, false, false, true, false, false, false, true, false},
        /* INSTALLING */   {false, false, false, false, false, false, false, false, true, false, false, true, false},
        /* PENDING_VERIFY */{false, false, false, false, false, false, false, false, false, true, false, false, true},
        /* HEALTH_CHECK */ {false, false, false, false, false, false, false, false, false, false, true, false, true},
        /* COMMITTED */    {false, true, false, false, false, false, false, false, false, false, false, false, false},
        /* ABORTED */      {false, true, false, false, false, false, false, false, false, false, false, false, false},
        /* ROLLED_BACK */  {false, true, false, false, false, false, false, false, false, false, false, false, false}
    };

    for (int from = 0; from <= RLP_TXN_ROLLED_BACK; from++) {
        for (int to = 0; to <= RLP_TXN_ROLLED_BACK; to++) {
            bool result = rlp_txn_transition_allowed(from, to);
            assert(result == expected[from][to]);
        }
    }

    /* Test out-of-range values */
    assert(rlp_txn_transition_allowed(13, 0) == false);
    assert(rlp_txn_transition_allowed(255, 0) == false);
    assert(rlp_txn_transition_allowed(0, 13) == false);
    assert(rlp_txn_transition_allowed(0, 255) == false);

    printf("  PASS test_txn_transition_matrix\n");
}

static void test_txn_power_loss_every_state(void) {
    for (int state = 0; state <= RLP_TXN_ROLLED_BACK; state++) {
        rlp_ota_txn_t txn = {0};
        txn.state = state;
        rlp_txn_seal(&txn);
        assert(rlp_txn_validate(&txn));

        /* Test with is_pending_verify = true */
        rlp_ota_txn_t txn_copy1 = txn;
        bool result1 = rlp_txn_recover(&txn_copy1, true);
        if (state == RLP_TXN_INSTALLING) {
            assert(result1 == true);
            assert(txn_copy1.state == RLP_TXN_PENDING_VERIFY);
            assert(txn_copy1.error_msg[0] == '\0');
            assert(rlp_txn_validate(&txn_copy1));
        } else if (state >= RLP_TXN_REQUESTED && state <= RLP_TXN_READY_TO_INSTALL) {
            assert(result1 == true);
            assert(txn_copy1.state == RLP_TXN_ABORTED);
            assert(strcmp(txn_copy1.error_msg, "Interrupted by reset/power loss") == 0);
            assert(rlp_txn_validate(&txn_copy1));
        } else {
            assert(result1 == false);
            assert(txn_copy1.state == state);
        }

        /* Test with is_pending_verify = false */
        rlp_ota_txn_t txn_copy2 = txn;
        bool result2 = rlp_txn_recover(&txn_copy2, false);
        if (state == RLP_TXN_PENDING_VERIFY || state == RLP_TXN_HEALTH_CHECK) {
            assert(result2 == true);
            assert(txn_copy2.state == RLP_TXN_ROLLED_BACK);
            assert(strcmp(txn_copy2.error_msg, "Bootloader rolled back image") == 0);
            assert(rlp_txn_validate(&txn_copy2));
        } else if (state >= RLP_TXN_REQUESTED && state <= RLP_TXN_INSTALLING) {
            assert(result2 == true);
            assert(txn_copy2.state == RLP_TXN_ABORTED);
            assert(strcmp(txn_copy2.error_msg, "Interrupted by reset/power loss") == 0);
            assert(rlp_txn_validate(&txn_copy2));
        } else {
            assert(result2 == false);
            assert(txn_copy2.state == state);
        }
    }

    printf("  PASS test_txn_power_loss_every_state\n");
}

static void test_semver_edge_cases(void) {
    /* Test NULL inputs */
    rlp_semver_t ver;
    assert(rlp_semver_parse(NULL, &ver) == false);
    assert(rlp_semver_parse("1.2.3", NULL) == false);

    /* Test empty string */
    assert(rlp_semver_parse("", &ver) == false);

    /* Test "v" prefix */
    assert(rlp_semver_parse("v1.2.3", &ver) == true);
    assert(ver.major == 1 && ver.minor == 2 && ver.patch == 3);
    assert(strcmp(ver.prerelease, "") == 0);

    /* Test 65535 and 65536 bounds */
    assert(rlp_semver_parse("65535.65535.65535", &ver) == true);
    assert(ver.major == 65535 && ver.minor == 65535 && ver.patch == 65535);

    /* Test overflow */
    assert(rlp_semver_parse("65536.1.1", &ver) == false);
    assert(rlp_semver_parse("1.65536.1", &ver) == false);
    assert(rlp_semver_parse("1.1.65536", &ver) == false);

    /* Test trailing garbage */
    assert(rlp_semver_parse("1.2.3abc", &ver) == false);
    assert(rlp_semver_parse("1.2.3-", &ver) == true);  /* Allow trailing dash */

    /* Test missing parts */
    assert(rlp_semver_parse("1.2", &ver) == false);
    assert(rlp_semver_parse("1", &ver) == false);

    /* Test prerelease to release upgrade */
    rlp_semver_t v1, v2;
    assert(rlp_semver_parse("1.2.3-alpha", &v1) == true);
    assert(rlp_semver_parse("1.2.3", &v2) == true);
    assert(rlp_semver_compare(&v1, &v2) < 0);  /* prerelease < release */
    assert(rlp_semver_compare(&v2, &v1) > 0);   /* release > prerelease */

    /* Test equal versions with different build numbers */
    rlp_fw_meta_t current = {0}, candidate = {0};
    strcpy(current.version, "1.2.3");
    strcpy(candidate.version, "1.2.3");
    current.build_number = 10;
    strcpy(current.hw_id, "hw1");
    strcpy(candidate.hw_id, "hw1");
    candidate.build_number = 5;

    /* Test that same version with lower build number is blocked */
    rlp_compat_result_t result = rlp_check_update_eligible(&current, &candidate, "hw1", 1);
    assert(result == RLP_COMPAT_ERR_DOWNGRADE);
    candidate.build_number = 10;
    assert(rlp_check_update_eligible(&current, &candidate, "hw1", 1) == RLP_COMPAT_OK);
    candidate.build_number = 11;
    assert(rlp_check_update_eligible(&current, &candidate, "hw1", 1) == RLP_COMPAT_OK);

    printf("  PASS test_semver_edge_cases\n");
}

static void test_touch_cal_usable_and_sanitize(void) {
    rlp_config_t cfg;
    rlp_cfg_set_defaults(&cfg);

    /* Defaults have touch_cal_valid == 0 */
    assert(!rlp_cfg_touch_cal_usable(&cfg));
    assert(!rlp_cfg_touch_cal_usable(NULL));

    /* Valid calibration with spans >= 400 passes */
    cfg.touch_cal_valid = 1;
    cfg.touch_cal[0] = 300;
    cfg.touch_cal[1] = 3900;
    cfg.touch_cal[2] = 300;
    cfg.touch_cal[3] = 3900;
    assert(rlp_cfg_touch_cal_usable(&cfg));

    /* Exact boundary: span 400 passes, 399 fails */
    cfg.touch_cal[0] = 100; cfg.touch_cal[1] = 500;
    cfg.touch_cal[2] = 200; cfg.touch_cal[3] = 600;
    assert(rlp_cfg_touch_cal_usable(&cfg));

    cfg.touch_cal[1] = 499;
    assert(!rlp_cfg_touch_cal_usable(&cfg));
    assert(rlp_cfg_sanitize(&cfg));
    assert(cfg.touch_cal_valid == 0);
    assert(rlp_cfg_validate(&cfg));

    /* Y span too small or inverted clears touch_cal_valid */
    cfg.touch_cal_valid = 1;
    cfg.touch_cal[0] = 300; cfg.touch_cal[1] = 3900;
    cfg.touch_cal[2] = 1000; cfg.touch_cal[3] = 1399;
    assert(!rlp_cfg_touch_cal_usable(&cfg));
    assert(rlp_cfg_sanitize(&cfg));
    assert(cfg.touch_cal_valid == 0);

    cfg.touch_cal_valid = 1;
    cfg.touch_cal[2] = 3000; cfg.touch_cal[3] = 500;
    assert(!rlp_cfg_touch_cal_usable(&cfg));
    assert(rlp_cfg_sanitize(&cfg));
    assert(cfg.touch_cal_valid == 0);

    /* Values > 4095 rejected and cleared */
    cfg.touch_cal_valid = 1;
    cfg.touch_cal[0] = 300; cfg.touch_cal[1] = 4096;
    cfg.touch_cal[2] = 300; cfg.touch_cal[3] = 3900;
    assert(!rlp_cfg_touch_cal_usable(&cfg));
    assert(rlp_cfg_sanitize(&cfg));
    assert(cfg.touch_cal_valid == 0);

    /* Non-0/1 touch_cal_valid rejected and cleared */
    cfg.touch_cal_valid = 2;
    cfg.touch_cal[0] = 300; cfg.touch_cal[1] = 3900;
    cfg.touch_cal[2] = 300; cfg.touch_cal[3] = 3900;
    assert(!rlp_cfg_touch_cal_usable(&cfg));
    assert(rlp_cfg_sanitize(&cfg));
    assert(cfg.touch_cal_valid == 0);

    /* Valid calibration is preserved by sanitize */
    cfg.touch_cal_valid = 1;
    cfg.touch_cal[0] = 300; cfg.touch_cal[1] = 3900;
    cfg.touch_cal[2] = 300; cfg.touch_cal[3] = 3900;
    rlp_cfg_seal(&cfg);
    assert(!rlp_cfg_sanitize(&cfg));
    assert(cfg.touch_cal_valid == 1);
    assert(rlp_cfg_validate(&cfg));

    printf("  PASS test_touch_cal_usable_and_sanitize\n");
}

static void test_rotation_and_reset_keep_touch(void) {
    rlp_config_t cfg;

    /* B1: validate still accepts 0..3 so old configs are repaired, not rejected */
    for (uint8_t r = 0; r <= 3; ++r) {
        rlp_cfg_set_defaults(&cfg);
        cfg.rotation = r;
        cfg.touch_cal_valid = 1;
        cfg.touch_cal[0] = 200; cfg.touch_cal[1] = 3800;
        cfg.touch_cal[2] = 250; cfg.touch_cal[3] = 3750;
        rlp_cfg_seal(&cfg);
        assert(rlp_cfg_validate(&cfg));

        if (r == 0 || r == 2) {
            assert(rlp_cfg_sanitize(&cfg));
            assert(cfg.rotation == 1);
            assert(cfg.touch_cal_valid == 0);
        } else {
            assert(!rlp_cfg_sanitize(&cfg));
            assert(cfg.rotation == r);
            assert(cfg.touch_cal_valid == 1);
        }
        assert(rlp_cfg_validate(&cfg));
    }

    /* B1: rotation > 3 turns into 1 and clears touch_cal_valid */
    rlp_cfg_set_defaults(&cfg);
    cfg.rotation = 9;
    cfg.touch_cal_valid = 1;
    cfg.touch_cal[0] = 200; cfg.touch_cal[1] = 3800;
    cfg.touch_cal[2] = 250; cfg.touch_cal[3] = 3750;
    rlp_cfg_seal(&cfg);
    assert(rlp_cfg_sanitize(&cfg));
    assert(cfg.rotation == 1 && cfg.touch_cal_valid == 0);

    /* B3: reset from rotation 1 keeps valid touch cal and flags */
    rlp_cfg_set_defaults(&cfg);
    cfg.brightness = 80;
    cfg.rotation = 1;
    cfg.touch_cal_valid = 1;
    cfg.touch_invert_x = 1;
    cfg.touch_invert_y = 0;
    cfg.touch_swap_xy = 1;
    cfg.touch_cal[0] = 210; cfg.touch_cal[1] = 3810;
    cfg.touch_cal[2] = 260; cfg.touch_cal[3] = 3760;
    rlp_cfg_reset_keep_touch(&cfg);
    assert(rlp_cfg_validate(&cfg));
    assert(cfg.brightness == 210 && cfg.rotation == 1);
    assert(cfg.touch_cal_valid == 1);
    assert(cfg.touch_invert_x == 1 && cfg.touch_invert_y == 0 && cfg.touch_swap_xy == 1);
    assert(cfg.touch_cal[0] == 210 && cfg.touch_cal[1] == 3810);
    assert(cfg.touch_cal[2] == 260 && cfg.touch_cal[3] == 3760);

    /* B3: reset from rotation 3 flips both invert flags */
    cfg.rotation = 3;
    cfg.touch_invert_x = 1;
    cfg.touch_invert_y = 0;
    cfg.touch_swap_xy = 1;
    rlp_cfg_reset_keep_touch(&cfg);
    assert(rlp_cfg_validate(&cfg));
    assert(cfg.rotation == 1 && cfg.touch_cal_valid == 1);
    assert(cfg.touch_invert_x == 0 && cfg.touch_invert_y == 1 && cfg.touch_swap_xy == 1);
    assert(cfg.touch_cal[0] == 210 && cfg.touch_cal[1] == 3810);

    /* B3: bad calibration is not kept */
    cfg.touch_cal_valid = 1;
    cfg.touch_cal[0] = 1000; cfg.touch_cal[1] = 1100;
    cfg.touch_invert_x = 1; cfg.touch_invert_y = 1; cfg.touch_swap_xy = 1;
    rlp_cfg_reset_keep_touch(&cfg);
    assert(rlp_cfg_validate(&cfg));
    assert(cfg.touch_cal_valid == 0);
    assert(cfg.touch_invert_x == 0 && cfg.touch_invert_y == 0 && cfg.touch_swap_xy == 0);

    /* B3: portrait rotation calibration is not kept */
    cfg.rotation = 2;
    cfg.touch_cal_valid = 1;
    cfg.touch_cal[0] = 200; cfg.touch_cal[1] = 3800;
    cfg.touch_cal[2] = 250; cfg.touch_cal[3] = 3750;
    cfg.touch_invert_x = 1; cfg.touch_invert_y = 1; cfg.touch_swap_xy = 1;
    rlp_cfg_reset_keep_touch(&cfg);
    assert(rlp_cfg_validate(&cfg));
    assert(cfg.rotation == 1 && cfg.touch_cal_valid == 0);
    assert(cfg.touch_invert_x == 0 && cfg.touch_invert_y == 0 && cfg.touch_swap_xy == 0);

    /* B3: NULL pointer is safe */
    rlp_cfg_reset_keep_touch(NULL);

    printf("  PASS test_rotation_and_reset_keep_touch\n");
}

int main(void) {
    printf("=== RL Phantom 2.4 Core C Unit Tests ===\n");
    test_semver_parse_and_compare();
    test_compatibility_and_update_eligibility();
    test_config_crc_sanitize_and_migration();
    test_touch_cal_usable_and_sanitize();
    test_rotation_and_reset_keep_touch();
    test_ota_txn_lifecycle_and_recovery();
    test_txn_transition_matrix();
    test_txn_power_loss_every_state();
    test_semver_edge_cases();
    printf("ALL CORE C UNIT TESTS PASSED!\n");
    return 0;
}
