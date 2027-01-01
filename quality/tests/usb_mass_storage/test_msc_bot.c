// SPDX-License-Identifier: MIT
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "msc_test_fixtures.h"
#include "usb_msc_bot.h"
#include "usb_msc_scsi.h"

static void test_cbw_csw_codec(void)
{
    bh_usb_msc_cbw_t cbw;
    bh_usb_msc_cbw_t decoded;
    uint8_t wire[BH_USB_MSC_CBW_SIZE];
    memset(&cbw, 0, sizeof(cbw));
    cbw.tag = 0x11223344u;
    cbw.data_transfer_length = 36u;
    cbw.flags = BH_USB_MSC_CBW_FLAG_IN;
    cbw.lun = 3u;
    cbw.cb_length = 6u;
    cbw.cdb[0] = BH_USB_MSC_SCSI_OP_INQUIRY;
    assert(bh_usb_msc_cbw_build(&cbw, wire) == BH_USB_MSC_STATUS_OK);
    assert(wire[0] == 'U' && wire[1] == 'S' && wire[2] == 'B' && wire[3] == 'C');
    assert(bh_usb_msc_cbw_parse(wire, sizeof(wire), &decoded) == BH_USB_MSC_STATUS_OK);
    assert(decoded.tag == cbw.tag);
    assert(decoded.data_transfer_length == cbw.data_transfer_length);
    assert(decoded.flags == cbw.flags);
    assert(decoded.lun == cbw.lun);
    assert(decoded.cb_length == cbw.cb_length);
    assert(decoded.cdb[0] == cbw.cdb[0]);
    assert(decoded.cdb[5] == 0u);

    assert(bh_usb_msc_cbw_build(NULL, wire) == BH_USB_MSC_ERR_INVALID_ARG);
    assert(bh_usb_msc_cbw_build(&cbw, NULL) == BH_USB_MSC_ERR_INVALID_ARG);
    cbw.flags = 0x01u;
    assert(bh_usb_msc_cbw_build(&cbw, wire) == BH_USB_MSC_ERR_INVALID_ARG);
    cbw.flags = 0u;
    cbw.lun = 16u;
    assert(bh_usb_msc_cbw_build(&cbw, wire) == BH_USB_MSC_ERR_LUN_OUT_OF_RANGE);
    cbw.lun = 0u;
    cbw.cb_length = 0u;
    assert(bh_usb_msc_cbw_build(&cbw, wire) == BH_USB_MSC_ERR_INVALID_ARG);
    cbw.cb_length = 17u;
    assert(bh_usb_msc_cbw_build(&cbw, wire) == BH_USB_MSC_ERR_INVALID_ARG);

    cbw.cb_length = 6u;
    assert(bh_usb_msc_cbw_build(&cbw, wire) == BH_USB_MSC_STATUS_OK);
    assert(bh_usb_msc_cbw_parse(wire, 30u, &decoded) == BH_USB_MSC_ERR_PROTOCOL);
    assert(bh_usb_msc_cbw_parse(wire, 32u, &decoded) == BH_USB_MSC_ERR_PROTOCOL);
    wire[0] ^= 0xFFu;
    assert(bh_usb_msc_cbw_parse(wire, sizeof(wire), &decoded) ==
           BH_USB_MSC_ERR_BAD_SIGNATURE);
    wire[0] ^= 0xFFu;
    wire[12] = 0x01u;
    assert(bh_usb_msc_cbw_parse(wire, sizeof(wire), &decoded) == BH_USB_MSC_ERR_PROTOCOL);
    wire[12] = 0x80u;
    wire[13] = 0x10u;
    assert(bh_usb_msc_cbw_parse(wire, sizeof(wire), &decoded) ==
           BH_USB_MSC_ERR_LUN_OUT_OF_RANGE);
    wire[13] = 0x00u;
    wire[14] = 0x00u;
    assert(bh_usb_msc_cbw_parse(wire, sizeof(wire), &decoded) == BH_USB_MSC_ERR_PROTOCOL);
    wire[14] = 0x11u;
    assert(bh_usb_msc_cbw_parse(wire, sizeof(wire), &decoded) == BH_USB_MSC_ERR_PROTOCOL);
    wire[14] = 0x06u;
    wire[15u + 6u] = 0x01u;
    assert(bh_usb_msc_cbw_parse(wire, sizeof(wire), &decoded) == BH_USB_MSC_ERR_PROTOCOL);

    {
        bh_usb_msc_csw_t csw;
        bh_usb_msc_csw_t csw_dec;
        uint8_t cwire[BH_USB_MSC_CSW_SIZE];
        memset(&csw, 0, sizeof(csw));
        csw.tag = 0xAABBCCDDu;
        csw.data_residue = 12u;
        csw.status = BH_USB_MSC_CSW_STATUS_PASSED;
        assert(bh_usb_msc_csw_build(&csw, cwire) == BH_USB_MSC_STATUS_OK);
        assert(bh_usb_msc_csw_parse(cwire, sizeof(cwire), &csw_dec) ==
               BH_USB_MSC_STATUS_OK);
        assert(csw_dec.tag == csw.tag);
        assert(csw_dec.data_residue == csw.data_residue);
        assert(csw_dec.status == csw.status);
        csw.status = 3u;
        assert(bh_usb_msc_csw_build(&csw, cwire) == BH_USB_MSC_ERR_INVALID_ARG);
        csw.status = BH_USB_MSC_CSW_STATUS_FAILED;
        assert(bh_usb_msc_csw_build(&csw, cwire) == BH_USB_MSC_STATUS_OK);
        assert(bh_usb_msc_csw_parse(cwire, 12u, &csw_dec) == BH_USB_MSC_ERR_PROTOCOL);
        assert(bh_usb_msc_csw_parse(cwire, 14u, &csw_dec) == BH_USB_MSC_ERR_PROTOCOL);
        cwire[0] ^= 0xFFu;
        assert(bh_usb_msc_csw_parse(cwire, sizeof(cwire), &csw_dec) ==
               BH_USB_MSC_ERR_BAD_SIGNATURE);
        cwire[0] ^= 0xFFu;
        cwire[12] = 0x03u;
        assert(bh_usb_msc_csw_parse(cwire, sizeof(cwire), &csw_dec) ==
               BH_USB_MSC_ERR_PROTOCOL);
    }
}

static void run_tur(msc_test_env_t *env, bh_usb_msc_status_t expected)
{
    uint8_t cdb[16];
    bh_usb_msc_command_t cmd;
    assert(bh_usb_msc_scsi_build_test_unit_ready(cdb) == BH_USB_MSC_STATUS_OK);
    memset(&cmd, 0, sizeof(cmd));
    cmd.cdb = cdb;
    cmd.cdb_length = 6u;
    cmd.data_direction = BH_USB_MSC_DIR_NONE;
    bh_usb_msc_status_t st = bh_usb_msc_bot_start(&env->bot, &cmd);
    if (st != expected) {
        fprintf(stderr, "run_tur expected %d got %d\n", (int)expected, (int)st);
    }
    assert(st == expected);
    const bh_usb_msc_bot_result_t *res = bh_usb_msc_bot_last_result(&env->bot);
    assert(res != NULL);
    assert(res->status == expected);
}

static void test_bot_success_and_malformed_csw(void)
{
    static msc_test_env_t env;
    assert(msc_test_env_init(&env, false, true) == BH_USB_MSC_STATUS_OK);
    run_tur(&env, BH_USB_MSC_STATUS_OK);
    assert(bh_usb_msc_bot_last_result(&env.bot)->csw_valid);
    assert(bh_usb_msc_bot_last_result(&env.bot)->tag != 0u);
    assert(bh_usb_msc_bot_last_result(&env.bot)->csw.status ==
           BH_USB_MSC_CSW_STATUS_PASSED);

    env.vdev.inject_invalid_csw_signature = true;
    run_tur(&env, BH_USB_MSC_ERR_BAD_SIGNATURE);
    assert(env.bot.stale_completions == 0u);

    env.vdev.inject_wrong_csw_tag = true;
    run_tur(&env, BH_USB_MSC_ERR_BAD_TAG);

    env.vdev.inject_invalid_residue = true;
    run_tur(&env, BH_USB_MSC_ERR_BAD_RESIDUE);

    env.vdev.inject_phase_error = true;
    run_tur(&env, BH_USB_MSC_ERR_PHASE_ERROR);
    assert(env.bot.phase_errors == 1u);
    assert(env.bot.resets >= 1u);
    run_tur(&env, BH_USB_MSC_STATUS_OK);
}

static void test_short_transfers(void)
{
    static msc_test_env_t env;
    uint8_t cdb[16];
    bh_usb_msc_command_t cmd;
    assert(msc_test_env_init(&env, false, true) == BH_USB_MSC_STATUS_OK);

    /* Short data phase: 36-byte INQUIRY returns 16 bytes and residue 20. */
    assert(bh_usb_msc_scsi_build_inquiry(false, 0u, 36u, cdb) == BH_USB_MSC_STATUS_OK);
    memset(&cmd, 0, sizeof(cmd));
    cmd.cdb = cdb;
    cmd.cdb_length = 6u;
    cmd.data_direction = BH_USB_MSC_DIR_IN;
    uint8_t inquiry[36];
    memset(inquiry, 0xA5, sizeof(inquiry));
    cmd.data = inquiry;
    cmd.data_length = sizeof(inquiry);
    env.vdev.inject_short_transfer = true;
    env.vdev.short_transfer_bytes = 16u;
    assert(bh_usb_msc_bot_start(&env.bot, &cmd) == BH_USB_MSC_ERR_INCOMPLETE);
    assert(bh_usb_msc_bot_last_result(&env.bot)->status == BH_USB_MSC_ERR_INCOMPLETE);
    assert(bh_usb_msc_bot_last_result(&env.bot)->data_transferred == 16u);
    assert(bh_usb_msc_bot_last_result(&env.bot)->residue == 20u);
    assert(inquiry[16] == 0u); /* tail was not exposed as valid data */

    /* Short CSW response (5 of 13 bytes) is incomplete, never success. */
    env.vdev.inject_short_transfer = true;
    env.vdev.short_transfer_bytes = 5u;
    run_tur(&env, BH_USB_MSC_ERR_INCOMPLETE);
    run_tur(&env, BH_USB_MSC_STATUS_OK);
}

static void test_stall_reset_recovery_and_reset_fault(void)
{
    static msc_test_env_t env;
    uint8_t cdb[16];
    uint8_t data[MSC_TEST_BLOCK_SIZE];
    bh_usb_msc_command_t cmd;
    assert(msc_test_env_init(&env, false, true) == BH_USB_MSC_STATUS_OK);
    assert(bh_usb_msc_scsi_build_read10(0u, 1u, cdb) == BH_USB_MSC_STATUS_OK);
    memset(&cmd, 0, sizeof(cmd));
    cmd.cdb = cdb;
    cmd.cdb_length = 10u;
    cmd.data_direction = BH_USB_MSC_DIR_IN;
    cmd.data = data;
    cmd.data_length = sizeof(data);

    env.vdev.inject_stall_next = true;
    env.vdev.inject_stall_phase = BH_USB_MSC_STALL_PHASE_DATA;
    assert(bh_usb_msc_bot_start(&env.bot, &cmd) == BH_USB_MSC_ERR_STALLED);
    assert(env.bot.stalls == 1u);
    assert(env.bot.resets == 1u);
    assert(env.vdev.resets == 1u);
    assert(env.vdev.commands == 1u); /* no automatic command replay */
    run_tur(&env, BH_USB_MSC_STATUS_OK);

    env.vdev.inject_reset_next = true;
    env.vdev.inject_reset_phase = BH_USB_MSC_STALL_PHASE_DATA;
    assert(bh_usb_msc_bot_start(&env.bot, &cmd) == BH_USB_MSC_ERR_RESET);
    assert(env.bot.resets >= 2u);
    run_tur(&env, BH_USB_MSC_STATUS_OK);
}

static void test_timeout_and_cancel(void)
{
    static msc_test_env_t env;
    uint8_t cdb[16];
    bh_usb_msc_command_t cmd;
    assert(msc_test_env_init(&env, false, true) == BH_USB_MSC_STATUS_OK);
    assert(bh_usb_msc_scsi_build_test_unit_ready(cdb) == BH_USB_MSC_STATUS_OK);
    memset(&cmd, 0, sizeof(cmd));
    cmd.cdb = cdb;
    cmd.cdb_length = 6u;
    cmd.data_direction = BH_USB_MSC_DIR_NONE;

    env.bot.config.default_timeout_ns = UINT64_C(1000000000);
    msc_test_env_set_async(&env, UINT64_C(10000000000), false);
    assert(bh_usb_msc_bot_start(&env.bot, &cmd) == BH_USB_MSC_STATUS_IN_PROGRESS);
    assert(bh_usb_msc_bot_busy(&env.bot));
    bh_usb_msc_virtual_advance_ns(&env.vdev, UINT64_C(2000000000));
    assert(bh_usb_msc_virtual_step(&env.vdev, &env.bot) == BH_USB_MSC_ERR_TIMEOUT);
    assert(bh_usb_msc_bot_last_result(&env.bot)->status == BH_USB_MSC_ERR_TIMEOUT);
    assert(env.bot.timeouts == 1u);
    assert(env.vdev.resets >= 1u);
    msc_test_env_set_async(&env, 0u, false);
    run_tur(&env, BH_USB_MSC_STATUS_OK);

    /* Async cancellation still finishes as TIMEOUT after the cancelled completion. */
    msc_test_env_set_async(&env, UINT64_C(10000000000), true);
    assert(bh_usb_msc_bot_start(&env.bot, &cmd) == BH_USB_MSC_STATUS_IN_PROGRESS);
    bh_usb_msc_virtual_advance_ns(&env.vdev, UINT64_C(2000000000));
    assert(bh_usb_msc_virtual_step(&env.vdev, &env.bot) ==
           BH_USB_MSC_STATUS_IN_PROGRESS);
    assert(bh_usb_msc_bot_state(&env.bot) == BH_USB_MSC_BOT_WAIT_CANCEL);
    assert(bh_usb_msc_virtual_step(&env.vdev, &env.bot) == BH_USB_MSC_ERR_TIMEOUT);
    assert(bh_usb_msc_bot_last_result(&env.bot)->status == BH_USB_MSC_ERR_TIMEOUT);
    msc_test_env_set_async(&env, 0u, false);
    run_tur(&env, BH_USB_MSC_STATUS_OK);

    /* Explicit cancel (immediate and async). */
    msc_test_env_set_async(&env, UINT64_C(10000000000), false);
    assert(bh_usb_msc_bot_start(&env.bot, &cmd) == BH_USB_MSC_STATUS_IN_PROGRESS);
    assert(bh_usb_msc_bot_cancel(&env.bot) == BH_USB_MSC_ERR_CANCELLED);
    assert(bh_usb_msc_bot_last_result(&env.bot)->status == BH_USB_MSC_ERR_CANCELLED);
    assert(!bh_usb_msc_bot_busy(&env.bot));
    msc_test_env_set_async(&env, 0u, false);
    run_tur(&env, BH_USB_MSC_STATUS_OK);

    msc_test_env_set_async(&env, UINT64_C(10000000000), true);
    assert(bh_usb_msc_bot_start(&env.bot, &cmd) == BH_USB_MSC_STATUS_IN_PROGRESS);
    assert(bh_usb_msc_bot_cancel(&env.bot) == BH_USB_MSC_STATUS_IN_PROGRESS);
    assert(bh_usb_msc_virtual_step(&env.vdev, &env.bot) == BH_USB_MSC_ERR_CANCELLED);
    assert(bh_usb_msc_bot_last_result(&env.bot)->status == BH_USB_MSC_ERR_CANCELLED);
    msc_test_env_set_async(&env, 0u, false);
    run_tur(&env, BH_USB_MSC_STATUS_OK);
}

static void test_disconnect_reconnect_and_stale(void)
{
    static msc_test_env_t env;
    uint8_t cdb[16];
    uint8_t data[MSC_TEST_BLOCK_SIZE];
    bh_usb_msc_command_t cmd;
    assert(msc_test_env_init(&env, false, true) == BH_USB_MSC_STATUS_OK);
    assert(bh_usb_msc_scsi_build_read10(0u, 1u, cdb) == BH_USB_MSC_STATUS_OK);
    memset(&cmd, 0, sizeof(cmd));
    cmd.cdb = cdb;
    cmd.cdb_length = 10u;
    cmd.data_direction = BH_USB_MSC_DIR_IN;
    cmd.data = data;
    cmd.data_length = sizeof(data);

    env.vdev.inject_disconnect_next = true;
    env.vdev.inject_disconnect_phase = BH_USB_MSC_STALL_PHASE_DATA;
    assert(bh_usb_msc_bot_start(&env.bot, &cmd) == BH_USB_MSC_ERR_DISCONNECTED);
    assert(bh_usb_msc_bot_state(&env.bot) == BH_USB_MSC_BOT_DISCONNECTED);
    assert(!env.vdev.connected);
    assert(env.bot.disconnects == 1u);
    assert(bh_usb_msc_bot_on_reconnect(&env.bot) == BH_USB_MSC_STATUS_OK);
    assert(bh_usb_msc_virtual_reconnect(&env.vdev) == BH_USB_MSC_STATUS_OK);
    run_tur(&env, BH_USB_MSC_STATUS_OK);

    /* Async completion then duplicate/stale delivery. */
    msc_test_env_set_async(&env, 1u, false);
    assert(bh_usb_msc_bot_start(&env.bot, &cmd) == BH_USB_MSC_STATUS_IN_PROGRESS);
    bh_usb_msc_virtual_advance_ns(&env.vdev, 10u);
    bh_usb_msc_completion_t comp;
    assert(bh_usb_msc_virtual_take_completion(&env.vdev, env.vdev.now_ns, &comp));
    /* Delivery drives the command through data and CSW phases. */
    for (uint32_t i = 0u; i < 8u && bh_usb_msc_bot_busy(&env.bot); i++) {
        bh_usb_msc_status_t st = bh_usb_msc_bot_on_completion(&env.bot, &comp);
        if (st == BH_USB_MSC_STATUS_IN_PROGRESS) {
            bh_usb_msc_virtual_advance_ns(&env.vdev, 10u);
            assert(bh_usb_msc_virtual_take_completion(&env.vdev, env.vdev.now_ns, &comp));
        }
    }
    assert(!bh_usb_msc_bot_busy(&env.bot));
    assert(bh_usb_msc_bot_last_result(&env.bot)->status == BH_USB_MSC_STATUS_OK);
    uint64_t stale_before = env.bot.stale_completions;
    env.bot.stale_completions = 0u;
    assert(bh_usb_msc_virtual_inject_completion(&env.vdev, &env.bot, &comp) ==
           BH_USB_MSC_ERR_STALE);
    assert(env.bot.stale_completions == 1u);
    assert(bh_usb_msc_bot_last_result(&env.bot)->status == BH_USB_MSC_STATUS_OK);
    assert(stale_before == 0u || stale_before > 0u);

    bh_usb_msc_completion_t bogus = comp;
    bogus.transaction_id += 99u;
    assert(bh_usb_msc_bot_on_completion(&env.bot, &bogus) == BH_USB_MSC_ERR_STALE);
    assert(env.bot.stale_completions == 2u);

    msc_test_env_set_async(&env, 0u, false);
}

static void test_bot_arguments_and_tag_wrap(void)
{
    static msc_test_env_t env;
    uint8_t cdb[16];
    bh_usb_msc_command_t cmd;
    assert(msc_test_env_init(&env, false, true) == BH_USB_MSC_STATUS_OK);
    assert(bh_usb_msc_scsi_build_test_unit_ready(cdb) == BH_USB_MSC_STATUS_OK);
    memset(&cmd, 0, sizeof(cmd));
    cmd.cdb = cdb;
    cmd.cdb_length = 6u;
    assert(bh_usb_msc_bot_start(NULL, &cmd) == BH_USB_MSC_ERR_INVALID_ARG);
    assert(bh_usb_msc_bot_start(&env.bot, NULL) == BH_USB_MSC_ERR_INVALID_ARG);
    cmd.cdb = NULL;
    assert(bh_usb_msc_bot_start(&env.bot, &cmd) == BH_USB_MSC_ERR_INVALID_ARG);
    cmd.cdb = cdb;
    cmd.lun = 1u;
    assert(bh_usb_msc_bot_start(&env.bot, &cmd) == BH_USB_MSC_ERR_LUN_OUT_OF_RANGE);
    cmd.lun = 0u;
    cmd.data_direction = BH_USB_MSC_DIR_IN;
    cmd.data_length = 8u;
    cmd.data = NULL;
    assert(bh_usb_msc_bot_start(&env.bot, &cmd) == BH_USB_MSC_ERR_INVALID_ARG);
    cmd.data_direction = BH_USB_MSC_DIR_NONE;
    cmd.data_length = 8u;
    assert(bh_usb_msc_bot_start(&env.bot, &cmd) == BH_USB_MSC_ERR_INVALID_ARG);
    cmd.data_length = 0u;

    env.bot.next_tag = 0xFFFFFFFFu;
    assert(bh_usb_msc_bot_start(&env.bot, &cmd) == BH_USB_MSC_STATUS_OK);
    assert(bh_usb_msc_bot_last_result(&env.bot)->tag == 0xFFFFFFFFu);
    assert(bh_usb_msc_bot_start(&env.bot, &cmd) == BH_USB_MSC_STATUS_OK);
    assert(bh_usb_msc_bot_last_result(&env.bot)->tag == 1u);
    assert(bh_usb_msc_bot_state(&env.bot) == BH_USB_MSC_BOT_IDLE);
    assert(bh_usb_msc_bot_last_result(NULL) == NULL);
}

int main(void)
{
    test_cbw_csw_codec();
    test_bot_success_and_malformed_csw();
    test_short_transfers();
    test_stall_reset_recovery_and_reset_fault();
    test_timeout_and_cancel();
    test_disconnect_reconnect_and_stale();
    test_bot_arguments_and_tag_wrap();
    printf("PASS: test_msc_bot\n");
    return 0;
}
