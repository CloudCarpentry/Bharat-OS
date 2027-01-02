/* BH-STORAGE-P0-006A: portable NVMe codec, namespace and block adapter tests. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>

#include "nvme_protocol.h"
#include "nvme_namespace.h"
#include "nvme_block.h"

static int g_sections = 0;

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        exit(1); \
    } \
} while (0)

static void section(const char *name) {
    printf("  %s...\n", name);
    g_sections++;
}

static void wr16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
}

static void wr32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
    p[2] = (uint8_t)((v >> 16) & 0xFFU);
    p[3] = (uint8_t)((v >> 24) & 0xFFU);
}

static void wr64(uint8_t *p, uint64_t v) {
    wr32(p, (uint32_t)(v & 0xFFFFFFFFULL));
    wr32(p + 4, (uint32_t)((v >> 32) & 0xFFFFFFFFULL));
}

static void wr_padded(uint8_t *dst, size_t len, const char *s) {
    size_t i = 0U;
    while (i < len && s[i] != '\0') {
        dst[i] = (uint8_t)s[i];
        i++;
    }
    while (i < len) {
        dst[i++] = 0x20U;
    }
}

static void test_codec_layouts(void) {
    section("exact command and completion binary layouts");

    /* Identify Controller: independent byte fixture. */
    nvme_command_t cmd;
    CHECK(nvme_cmd_identify(0x1234U, 0U, NVME_CNS_CONTROLLER,
                            0x1122334455667788ULL, 0U, &cmd) == NVME_CODEC_OK);
    uint8_t bytes[NVME_SQE_SIZE];
    nvme_cmd_encode(&cmd, bytes);
    uint8_t expected[NVME_SQE_SIZE];
    memset(expected, 0, sizeof(expected));
    expected[0] = 0x06;
    expected[2] = 0x34;
    expected[3] = 0x12;
    expected[24] = 0x88; expected[25] = 0x77;
    expected[26] = 0x66; expected[27] = 0x55;
    expected[28] = 0x44; expected[29] = 0x33;
    expected[30] = 0x22; expected[31] = 0x11;
    expected[40] = 0x01;
    CHECK(memcmp(bytes, expected, NVME_SQE_SIZE) == 0);
    nvme_command_t decoded;
    nvme_cmd_decode(bytes, &decoded);
    CHECK(decoded.opcode == cmd.opcode && decoded.command_id == cmd.command_id);
    CHECK(decoded.prp1 == cmd.prp1 && decoded.cdw10 == cmd.cdw10);

    /* Create I/O SQ. */
    CHECK(nvme_cmd_create_sq(0xABCDU, 2U, 15U, 1U, 2U, true, &cmd) == NVME_CODEC_OK);
    nvme_cmd_encode(&cmd, bytes);
    memset(expected, 0, sizeof(expected));
    expected[0] = 0x01;
    expected[2] = 0xCD; expected[3] = 0xAB;
    expected[40] = 0x02; expected[41] = 0x00; expected[42] = 0x0F; expected[43] = 0x00;
    expected[44] = 0x05; expected[45] = 0x00; expected[46] = 0x01; expected[47] = 0x00;
    CHECK(memcmp(bytes, expected, NVME_SQE_SIZE) == 0);

    /* Create I/O CQ. */
    CHECK(nvme_cmd_create_cq(0x0001U, 2U, 15U, 3U, true, true, &cmd) == NVME_CODEC_OK);
    nvme_cmd_encode(&cmd, bytes);
    memset(expected, 0, sizeof(expected));
    expected[0] = 0x05;
    expected[2] = 0x01;
    expected[40] = 0x02; expected[42] = 0x0F;
    expected[44] = 0x03; expected[46] = 0x03;
    CHECK(memcmp(bytes, expected, NVME_SQE_SIZE) == 0);

    /* Delete I/O SQ and CQ. */
    CHECK(nvme_cmd_delete_sq(0x0002U, 2U, &cmd) == NVME_CODEC_OK);
    nvme_cmd_encode(&cmd, bytes);
    memset(expected, 0, sizeof(expected));
    expected[0] = 0x00;
    expected[2] = 0x02;
    expected[40] = 0x02;
    CHECK(memcmp(bytes, expected, NVME_SQE_SIZE) == 0);

    CHECK(nvme_cmd_delete_cq(0x0003U, 3U, &cmd) == NVME_CODEC_OK);
    nvme_cmd_encode(&cmd, bytes);
    memset(expected, 0, sizeof(expected));
    expected[0] = 0x04;
    expected[2] = 0x03;
    expected[40] = 0x03;
    CHECK(memcmp(bytes, expected, NVME_SQE_SIZE) == 0);

    /* NVM Write: SLBA split across CDW10/CDW11, NLB encoded 0-based. */
    CHECK(nvme_cmd_nvm_write(0x0001U, 1U, 0x1122334455667788ULL, 3U,
                             0x2000000000001000ULL, 0x2000000000002000ULL,
                             &cmd) == NVME_CODEC_OK);
    nvme_cmd_encode(&cmd, bytes);
    memset(expected, 0, sizeof(expected));
    expected[0] = NVME_OP_NVM_WRITE;
    expected[1] = 0x00;
    expected[2] = 0x01; expected[3] = 0x00;
    expected[4] = 0x01; expected[5] = 0x00; expected[6] = 0x00; expected[7] = 0x00;
    expected[24] = 0x00; expected[25] = 0x10; expected[31] = 0x20;
    expected[32] = 0x00; expected[33] = 0x20; expected[39] = 0x20;
    expected[40] = 0x88; expected[41] = 0x77;
    expected[42] = 0x66; expected[43] = 0x55;
    expected[44] = 0x44; expected[45] = 0x33;
    expected[46] = 0x22; expected[47] = 0x11;
    expected[48] = 0x02; expected[49] = 0x00;
    CHECK(memcmp(bytes, expected, NVME_SQE_SIZE) == 0);

    /* NVM Read. */
    CHECK(nvme_cmd_nvm_read(0x0004U, 2U, 0xAABBCCDDEEFF0011ULL, 65536U,
                            0x1000ULL, 0ULL, &cmd) == NVME_CODEC_OK);
    nvme_cmd_encode(&cmd, bytes);
    CHECK(bytes[0] == NVME_OP_NVM_READ);
    CHECK(bytes[4] == 2U);
    CHECK(bytes[40] == 0x11 && bytes[41] == 0x00 && bytes[42] == 0xFF && bytes[43] == 0xEE);
    CHECK(bytes[44] == 0xDD && bytes[45] == 0xCC && bytes[46] == 0xBB && bytes[47] == 0xAA);
    CHECK(bytes[48] == 0xFF && bytes[49] == 0xFF); /* 65536 - 1 */

    /* Flush. */
    CHECK(nvme_cmd_flush(0x0005U, 0xFFFFFFFFU, &cmd) == NVME_CODEC_OK);
    nvme_cmd_encode(&cmd, bytes);
    memset(expected, 0, sizeof(expected));
    expected[0] = NVME_OP_NVM_FLUSH;
    expected[2] = 0x05;
    expected[4] = 0xFF; expected[5] = 0xFF; expected[6] = 0xFF; expected[7] = 0xFF;
    CHECK(memcmp(bytes, expected, NVME_SQE_SIZE) == 0);

    /* Completion Queue Entry fixture with phase=1. */
    nvme_completion_t cqe;
    memset(&cqe, 0, sizeof(cqe));
    cqe.result = 0x11223344U;
    cqe.sq_head = 0x0102U;
    cqe.sq_id = 0x0304U;
    cqe.command_id = 0x0506U;
    cqe.status_field = (uint16_t)(nvme_status_make(NVME_SCT_COMMAND_SPECIFIC,
                                                    NVME_SC_LBA_OUT_OF_RANGE, true) | 1U);
    uint8_t cbytes[NVME_CQE_SIZE];
    nvme_cqe_encode(&cqe, cbytes);
    uint8_t cexpected[NVME_CQE_SIZE];
    memset(cexpected, 0, sizeof(cexpected));
    cexpected[0] = 0x44; cexpected[1] = 0x33;
    cexpected[2] = 0x22; cexpected[3] = 0x11;
    cexpected[8] = 0x02; cexpected[9] = 0x01;
    cexpected[10] = 0x04; cexpected[11] = 0x03;
    cexpected[12] = 0x06; cexpected[13] = 0x05;
    /* 0x8000 DNR | 0x0200 SCT | 0x0100 SC | 0x0001 phase = 0x8301 */
    cexpected[14] = 0x01; cexpected[15] = 0x83;
    CHECK(memcmp(cbytes, cexpected, NVME_CQE_SIZE) == 0);
    nvme_completion_t cdec;
    nvme_cqe_decode(cbytes, &cdec);
    CHECK(cdec.result == 0x11223344U);
    CHECK(cdec.sq_head == 0x0102U && cdec.sq_id == 0x0304U);
    CHECK(cdec.command_id == 0x0506U);
    CHECK(nvme_cqe_phase(&cdec) == 1U);
    CHECK(nvme_cqe_status_type(&cdec) == NVME_SCT_COMMAND_SPECIFIC);
    CHECK(nvme_cqe_status_code(&cdec) == NVME_SC_LBA_OUT_OF_RANGE);
    CHECK(nvme_cqe_dnr(&cdec));
    CHECK(nvme_cqe_with_phase(&cdec, 0U) == (uint16_t)(cdec.status_field & 0xFFFEU));
}

static void test_command_validation(void) {
    section("command validation: fields, reserved bits, caps, PRP bounds");

    nvme_command_t cmd;
    CHECK(nvme_cmd_nvm_read(1U, 1U, 0U, 1U, 0x1000ULL, 0U, &cmd) == NVME_CODEC_OK);
    CHECK(nvme_cmd_validate_basic(&cmd) == NVME_CODEC_OK);
    CHECK(nvme_cmd_nvm_read(1U, 0U, 0U, 1U, 0x1000ULL, 0U, &cmd) == NVME_CODEC_INVALID_ARGUMENT);
    CHECK(nvme_cmd_nvm_read(1U, 0xFFFFFFFFU, 0U, 1U, 0x1000ULL, 0U, &cmd) == NVME_CODEC_INVALID_ARGUMENT);
    CHECK(nvme_cmd_nvm_read(1U, 1U, 0U, 0U, 0x1000ULL, 0U, &cmd) == NVME_CODEC_INVALID_ARGUMENT);
    CHECK(nvme_cmd_nvm_read(1U, 1U, 0U, 65537U, 0x1000ULL, 0U, &cmd) == NVME_CODEC_INVALID_ARGUMENT);
    CHECK(nvme_cmd_identify(1U, 1U, NVME_CNS_CONTROLLER, 0x1000ULL, 0U, &cmd) == NVME_CODEC_INVALID_ARGUMENT);
    CHECK(nvme_cmd_identify(1U, 0U, NVME_CNS_NAMESPACE, 0x1000ULL, 0U, &cmd) == NVME_CODEC_INVALID_ARGUMENT);
    CHECK(nvme_cmd_identify(1U, 1U, NVME_CNS_ACTIVE_NS_LIST, 0x1000ULL, 0U, &cmd) == NVME_CODEC_INVALID_ARGUMENT);
    CHECK(nvme_cmd_identify(1U, 1U, 0x7FU, 0x1000ULL, 0U, &cmd) == NVME_CODEC_UNSUPPORTED);
    CHECK(nvme_cmd_create_sq(1U, 0U, 15U, 1U, 0U, true, &cmd) == NVME_CODEC_INVALID_ARGUMENT);
    CHECK(nvme_cmd_create_sq(1U, 1U, 0U, 1U, 0U, true, &cmd) == NVME_CODEC_INVALID_ARGUMENT);
    CHECK(nvme_cmd_create_sq(1U, 1U, 15U, 0U, 0U, true, &cmd) == NVME_CODEC_INVALID_ARGUMENT);
    CHECK(nvme_cmd_create_sq(1U, 1U, 15U, 1U, 4U, true, &cmd) == NVME_CODEC_INVALID_ARGUMENT);
    CHECK(nvme_cmd_create_cq(1U, 0U, 15U, 0U, true, false, &cmd) == NVME_CODEC_INVALID_ARGUMENT);
    CHECK(nvme_cmd_create_cq(1U, 1U, 0U, 0U, true, false, &cmd) == NVME_CODEC_INVALID_ARGUMENT);
    CHECK(nvme_cmd_delete_sq(1U, 0U, &cmd) == NVME_CODEC_INVALID_ARGUMENT);
    CHECK(nvme_cmd_delete_cq(1U, 0U, &cmd) == NVME_CODEC_INVALID_ARGUMENT);
    CHECK(nvme_cmd_flush(1U, 0U, &cmd) == NVME_CODEC_INVALID_ARGUMENT);

    CHECK(nvme_cmd_nvm_write(1U, 1U, 0U, 1U, 0x1000ULL, 0U, &cmd) == NVME_CODEC_OK);
    cmd.flags = 0x01U; /* fused operation unsupported */
    CHECK(nvme_cmd_validate_basic(&cmd) == NVME_CODEC_UNSUPPORTED);
    cmd.flags = 0x04U; /* reserved flag bit */
    CHECK(nvme_cmd_validate_basic(&cmd) == NVME_CODEC_UNSUPPORTED);
    cmd.flags = 0x40U; /* SGL PSDT unsupported */
    CHECK(nvme_cmd_validate_basic(&cmd) == NVME_CODEC_UNSUPPORTED);
    cmd.flags = 0U;
    cmd.metadata_ptr = 0x1000ULL;
    CHECK(nvme_cmd_validate_basic(&cmd) == NVME_CODEC_UNSUPPORTED);
    cmd.metadata_ptr = 0U;
    cmd.cdw13 = 1U;
    CHECK(nvme_cmd_validate_basic(&cmd) == NVME_CODEC_INVALID_ARGUMENT);
    cmd.cdw13 = 0U;
    cmd.cdw12 |= 0x00010000U;
    CHECK(nvme_cmd_validate_basic(&cmd) == NVME_CODEC_INVALID_ARGUMENT);

    CHECK(nvme_cmd_identify(1U, 0U, NVME_CNS_CONTROLLER, 0x1000ULL, 0U, &cmd) == NVME_CODEC_OK);
    cmd.cdw11 = 1U;
    CHECK(nvme_cmd_validate_basic(&cmd) == NVME_CODEC_INVALID_ARGUMENT);
    cmd.cdw11 = 0U;
    cmd.cdw10 = 0x101U; /* reserved CNS upper bits */
    CHECK(nvme_cmd_validate_basic(&cmd) == NVME_CODEC_INVALID_ARGUMENT);

    CHECK(nvme_cmd_create_cq(1U, 1U, 15U, 0U, true, false, &cmd) == NVME_CODEC_OK);
    cmd.cdw12 = 1U;
    CHECK(nvme_cmd_validate_basic(&cmd) == NVME_CODEC_INVALID_ARGUMENT);
    cmd.cdw12 = 0U;
    cmd.cdw11 = 0x0004U; /* reserved bits in create CQ flags */
    CHECK(nvme_cmd_validate_basic(&cmd) == NVME_CODEC_INVALID_ARGUMENT);

    /* Capability and max transfer validation. */
    nvme_cmd_caps_t caps;
    memset(&caps, 0, sizeof(caps));
    caps.supported_commands = NVME_CMD_CAP_NVM_READ;
    caps.max_transfer_bytes = 1024U;
    caps.min_page_size = 4096U;
    caps.max_queue_depth = 16U;
    CHECK(nvme_cmd_nvm_read(1U, 1U, 0U, 2U, 0x1000ULL, 0U, &cmd) == NVME_CODEC_OK);
    CHECK(nvme_cmd_validate(&cmd, &caps, 4096U) == NVME_CODEC_OK);
    CHECK(nvme_cmd_nvm_read(1U, 1U, 0U, 3U, 0x1000ULL, 0U, &cmd) == NVME_CODEC_OK);
    CHECK(nvme_cmd_validate(&cmd, &caps, 4096U) == NVME_CODEC_OUT_OF_RANGE);
    CHECK(nvme_cmd_nvm_write(1U, 1U, 0U, 1U, 0x1000ULL, 0U, &cmd) == NVME_CODEC_OK);
    CHECK(nvme_cmd_validate(&cmd, &caps, 4096U) == NVME_CODEC_UNSUPPORTED);
    CHECK(nvme_cmd_identify(1U, 0U, NVME_CNS_CONTROLLER, 0x1000ULL, 0U, &cmd) == NVME_CODEC_OK);
    CHECK(nvme_cmd_validate(&cmd, &caps, 4096U) == NVME_CODEC_UNSUPPORTED);
    caps.supported_commands = NVME_CMD_CAP_ALL_ADMIN |
                              NVME_CMD_CAP_NVM_READ |
                              NVME_CMD_CAP_NVM_WRITE |
                              NVME_CMD_CAP_NVM_FLUSH;
    CHECK(nvme_cmd_validate(&cmd, &caps, 4096U) == NVME_CODEC_OK);
    CHECK(nvme_cmd_create_sq(1U, 1U, 31U, 1U, 0U, true, &cmd) == NVME_CODEC_OK);
    CHECK(nvme_cmd_validate(&cmd, &caps, 4096U) == NVME_CODEC_OUT_OF_RANGE);

    /* PRP validation. */
    CHECK(nvme_prp_validate(0x1000ULL, 0U, 4096U, 4096U) == NVME_CODEC_OK);
    CHECK(nvme_prp_validate(0x1F00ULL, 0U, 0x100U, 4096U) == NVME_CODEC_OK);
    CHECK(nvme_prp_validate(0x1F00ULL, 0U, 0x200U, 4096U) == NVME_CODEC_INVALID_ARGUMENT);
    CHECK(nvme_prp_validate(0x1F00ULL, 0x2000ULL, 0x200U, 4096U) == NVME_CODEC_OK);
    CHECK(nvme_prp_validate(0x1F00ULL, 0x2001ULL, 0x200U, 4096U) == NVME_CODEC_INVALID_ARGUMENT);
    CHECK(nvme_prp_validate(0x1000ULL, 0x2000ULL, 8192U, 4096U) == NVME_CODEC_OK);
    CHECK(nvme_prp_validate(0x1000ULL, 0x2000ULL, 8193U, 4096U) == NVME_CODEC_OUT_OF_RANGE);
    CHECK(nvme_prp_validate(0x1000ULL, 0U, 0U, 4096U) == NVME_CODEC_INVALID_ARGUMENT);
    CHECK(nvme_prp_validate(0U, 0U, 512U, 4096U) == NVME_CODEC_INVALID_ARGUMENT);
    CHECK(nvme_prp_validate(0x1000ULL, 0U, 512U, 0U) == NVME_CODEC_INVALID_ARGUMENT);
    CHECK(nvme_prp_validate(0x1000ULL, 0U, 512U, 2048U) == NVME_CODEC_INVALID_ARGUMENT);
    CHECK(nvme_prp_validate(0x1000ULL, 0U, 512U, 8192U) == NVME_CODEC_OK);
    CHECK(nvme_prp_validate(0x1000ULL, 0U, 512U, 65536U) == NVME_CODEC_OK);

    /* Descriptor keeps CPU buffer separate from DMA addresses. */
    uint8_t hostbuf[512];
    nvme_data_descriptor_t desc;
    CHECK(nvme_data_descriptor_init(&desc, hostbuf, 0x20000000ULL, 0U,
                                    512U, 4096U) == NVME_CODEC_OK);
    CHECK(desc.cpu_buffer == hostbuf);
    CHECK(desc.prp1 == 0x20000000ULL && desc.prp2 == 0U && desc.mapped);
    CHECK(nvme_data_descriptor_init(&desc, hostbuf, 0x20000001ULL,
                                    0x20001000ULL, 8191U, 4096U) == NVME_CODEC_OK);
    CHECK(nvme_cmd_nvm_read(1U, 1U, 0U, 1U, 0U, 0U, &cmd) == NVME_CODEC_OK);
    CHECK(nvme_cmd_apply_descriptor(&cmd, &desc) == NVME_CODEC_OK);
    CHECK(cmd.prp1 == 0x20000001ULL && cmd.prp2 == 0x20001000ULL);
}

static void build_ctrl_fixture(uint8_t buf[4096]) {
    memset(buf, 0, 4096);
    wr16(buf + 0, 0x1B36U);
    wr16(buf + 2, 0x1B36U);
    wr_padded(buf + 4, 20, "BHSN123456");
    wr_padded(buf + 24, 40, "Bharat Sim NVMe Controller");
    wr_padded(buf + 64, 8, "1.2.3");
    buf[77] = 2U; /* MDTS = 2 pages */
    wr16(buf + 78, 7U);
    wr32(buf + 80, 0x00010400U);
    buf[512] = 0x44U; /* min=4, max=4 => 16 entries */
    buf[513] = 0x44U;
    wr16(buf + 514, 64U);
    wr32(buf + 516, 3U);
    wr16(buf + 520, NVME_ONCS_COMPARE | NVME_ONCS_WRITE_ZEROES);
    buf[525] = 0x01U;
}

static void build_ns_fixture(uint8_t buf[4096], uint64_t nsze, uint64_t ncap,
                             uint64_t nuse, uint8_t nlbaf, uint8_t flbas,
                             uint32_t lbaf0, uint32_t lbaf1) {
    memset(buf, 0, 4096);
    wr64(buf + 0, nsze);
    wr64(buf + 8, ncap);
    wr64(buf + 16, nuse);
    buf[25] = nlbaf;
    buf[26] = flbas;
    wr32(buf + 128, lbaf0);
    wr32(buf + 132, lbaf1);
}

static void test_namespace_parsing(void) {
    section("bounded Identify Controller, Namespace and namespace list parsing");

    uint8_t ctrlbuf[4096];
    build_ctrl_fixture(ctrlbuf);
    nvme_controller_info_t ctrl;
    CHECK(nvme_parse_controller_identify(ctrlbuf, sizeof(ctrlbuf), &ctrl) == NVME_CODEC_OK);
    CHECK(ctrl.valid);
    CHECK(ctrl.vid == 0x1B36U && ctrl.ssvid == 0x1B36U);
    CHECK(strcmp(ctrl.serial, "BHSN123456") == 0);
    CHECK(strcmp(ctrl.model, "Bharat Sim NVMe Controller") == 0);
    CHECK(strcmp(ctrl.firmware, "1.2.3") == 0);
    CHECK(ctrl.mdts == 2U && ctrl.cntlid == 7U);
    CHECK(ctrl.min_sqes == 4U && ctrl.max_sqes == 4U);
    CHECK(ctrl.min_cqes == 4U && ctrl.max_cqes == 4U);
    CHECK(ctrl.maxcmd == 64U && ctrl.num_namespaces == 3U);
    CHECK(ctrl.compare_supported && ctrl.write_zeroes_supported);
    CHECK(!ctrl.reservations_supported && ctrl.volatile_write_cache_present);

    uint32_t max_bytes = 0U;
    CHECK(nvme_controller_max_transfer_bytes(&ctrl, 4096U, &max_bytes) == NVME_CODEC_OK);
    CHECK(max_bytes == 8192U);
    CHECK(nvme_controller_max_transfer_bytes(&ctrl, 2048U, &max_bytes) == NVME_CODEC_INVALID_ARGUMENT);
    ctrl.mdts = 0U;
    CHECK(nvme_controller_max_transfer_bytes(&ctrl, 4096U, &max_bytes) == NVME_CODEC_OK);
    CHECK(max_bytes == 0U);

    /* Invalid controller responses. */
    nvme_controller_info_t bad;
    build_ctrl_fixture(ctrlbuf);
    CHECK(nvme_parse_controller_identify(ctrlbuf, 100U, &bad) == NVME_CODEC_INVALID_ARGUMENT);
    build_ctrl_fixture(ctrlbuf);
    ctrlbuf[4] = 0x01U; /* non-printable serial */
    CHECK(nvme_parse_controller_identify(ctrlbuf, sizeof(ctrlbuf), &bad) == NVME_CODEC_INVALID_ARGUMENT);
    build_ctrl_fixture(ctrlbuf);
    ctrlbuf[512] = 0x54U; /* min=4, max=5 */
    ctrlbuf[512] = 0x45U;
    CHECK(nvme_parse_controller_identify(ctrlbuf, sizeof(ctrlbuf), &bad) == NVME_CODEC_INVALID_ARGUMENT);
    build_ctrl_fixture(ctrlbuf);
    ctrlbuf[512] = 0x50U; /* min=0, max=5? valid; use invalid max > 15 via low nibble? */
    ctrlbuf[512] = 0x40U; /* min=0 max=4 valid; then corrupt cqes min>max */
    ctrlbuf[513] = 0x14U; /* min=4 max=1 */
    CHECK(nvme_parse_controller_identify(ctrlbuf, sizeof(ctrlbuf), &bad) == NVME_CODEC_INVALID_ARGUMENT);
    CHECK(!bad.valid);

    /* 512-byte and 4096-byte namespace formats. */
    build_ctrl_fixture(ctrlbuf);
    CHECK(nvme_parse_controller_identify(ctrlbuf, sizeof(ctrlbuf), &ctrl) == NVME_CODEC_OK);
    uint8_t nsbuf[4096];
    nvme_namespace_info_t ns;
    uint32_t lbaf512 = ((uint32_t)9U) << 16;
    uint32_t lbaf4096 = ((uint32_t)12U) << 16;
    build_ns_fixture(nsbuf, 1000U, 1000U, 10U, 1U, 0U, lbaf512, lbaf4096);
    CHECK(nvme_parse_namespace_identify(nsbuf, sizeof(nsbuf), 1U, &ctrl, 4096U, &ns) == NVME_CODEC_OK);
    CHECK(ns.valid && ns.nsid == 1U && ns.nsze == 1000U);
    CHECK(ns.lba_format_count == 2U);
    CHECK(ns.lba_formats[0].block_size == 512U && ns.lba_formats[0].supported);
    CHECK(ns.lba_formats[1].block_size == 4096U && ns.lba_formats[1].supported);
    CHECK(ns.logical_block_size == 512U);
    CHECK(ns.capacity_bytes == 512000ULL);
    CHECK(ns.active_lba_format == 0U);
    CHECK(ns.max_transfer_bytes == 8192U);

    build_ns_fixture(nsbuf, 1000U, 1000U, 10U, 1U, 1U, lbaf512, lbaf4096);
    CHECK(nvme_parse_namespace_identify(nsbuf, sizeof(nsbuf), 2U, &ctrl, 4096U, &ns) == NVME_CODEC_OK);
    CHECK(ns.logical_block_size == 4096U);
    CHECK(ns.capacity_bytes == 4096000ULL);
    CHECK(ns.active_lba_format == 1U);

    /* Invalid namespace responses. */
    build_ns_fixture(nsbuf, 1000U, 1000U, 10U, 1U, 0U, lbaf512, lbaf4096);
    CHECK(nvme_parse_namespace_identify(nsbuf, 100U, 1U, &ctrl, 4096U, &ns) == NVME_CODEC_INVALID_ARGUMENT);
    CHECK(nvme_parse_namespace_identify(nsbuf, sizeof(nsbuf), 0U, &ctrl, 4096U, &ns) == NVME_CODEC_INVALID_ARGUMENT);
    CHECK(nvme_parse_namespace_identify(nsbuf, sizeof(nsbuf), 0xFFFFFFFFU, &ctrl, 4096U, &ns) == NVME_CODEC_INVALID_ARGUMENT);
    build_ns_fixture(nsbuf, 0U, 0U, 0U, 0U, 0U, lbaf512, 0U);
    CHECK(nvme_parse_namespace_identify(nsbuf, sizeof(nsbuf), 1U, &ctrl, 4096U, &ns) == NVME_CODEC_INVALID_ARGUMENT);
    build_ns_fixture(nsbuf, 100U, 99U, 0U, 0U, 0U, lbaf512, 0U);
    CHECK(nvme_parse_namespace_identify(nsbuf, sizeof(nsbuf), 1U, &ctrl, 4096U, &ns) == NVME_CODEC_INVALID_ARGUMENT);
    build_ns_fixture(nsbuf, 100U, 100U, 101U, 0U, 0U, lbaf512, 0U);
    CHECK(nvme_parse_namespace_identify(nsbuf, sizeof(nsbuf), 1U, &ctrl, 4096U, &ns) == NVME_CODEC_INVALID_ARGUMENT);
    build_ns_fixture(nsbuf, 100U, 100U, 0U, 64U, 0U, lbaf512, 0U);
    CHECK(nvme_parse_namespace_identify(nsbuf, sizeof(nsbuf), 1U, &ctrl, 4096U, &ns) == NVME_CODEC_INVALID_ARGUMENT);
    build_ns_fixture(nsbuf, 100U, 100U, 0U, 1U, 2U, lbaf512, lbaf4096);
    CHECK(nvme_parse_namespace_identify(nsbuf, sizeof(nsbuf), 1U, &ctrl, 4096U, &ns) == NVME_CODEC_INVALID_ARGUMENT);
    build_ns_fixture(nsbuf, 100U, 100U, 0U, 0U, 0x20U, lbaf512, 0U);
    CHECK(nvme_parse_namespace_identify(nsbuf, sizeof(nsbuf), 1U, &ctrl, 4096U, &ns) == NVME_CODEC_INVALID_ARGUMENT);
    build_ns_fixture(nsbuf, 100U, 100U, 0U, 0U, 0U, (8U << 16), 0U); /* 256-byte LBADS 8 */
    CHECK(nvme_parse_namespace_identify(nsbuf, sizeof(nsbuf), 1U, &ctrl, 4096U, &ns) == NVME_CODEC_UNSUPPORTED);
    build_ns_fixture(nsbuf, 100U, 100U, 0U, 0U, 0U, ((9U << 16) | 0xFC000000U), 0U);
    CHECK(nvme_parse_namespace_identify(nsbuf, sizeof(nsbuf), 1U, &ctrl, 4096U, &ns) == NVME_CODEC_INVALID_ARGUMENT);
    /* Capacity byte overflow: UINT64_MAX blocks * 512. */
    build_ns_fixture(nsbuf, UINT64_MAX, UINT64_MAX, 0U, 0U, 0U, lbaf512, 0U);
    CHECK(nvme_parse_namespace_identify(nsbuf, sizeof(nsbuf), 1U, &ctrl, 4096U, &ns) == NVME_CODEC_OVERFLOW);
    /* Active 4096-byte format overflow. */
    build_ns_fixture(nsbuf, (UINT64_MAX / 4096ULL) + 1ULL,
                     (UINT64_MAX / 4096ULL) + 1ULL, 0U, 1U, 1U, lbaf512, lbaf4096);
    CHECK(nvme_parse_namespace_identify(nsbuf, sizeof(nsbuf), 1U, &ctrl, 4096U, &ns) == NVME_CODEC_OVERFLOW);

    /* Active namespace list. */
    uint8_t listbuf[4096];
    memset(listbuf, 0, sizeof(listbuf));
    wr32(listbuf + 0, 3U);
    wr32(listbuf + 4, 5U);
    wr32(listbuf + 8, 0U);
    wr32(listbuf + 12, 99U); /* ignored after terminator */
    uint32_t ids[8];
    size_t count = 99U;
    CHECK(nvme_parse_ns_list(listbuf, sizeof(listbuf), ids, 8U, &count) == NVME_CODEC_OK);
    CHECK(count == 2U && ids[0] == 3U && ids[1] == 5U);
    memset(listbuf, 0, sizeof(listbuf));
    wr32(listbuf + 0, 4U);
    CHECK(nvme_parse_ns_list(listbuf, sizeof(listbuf), ids, 0U, &count) == NVME_CODEC_OUT_OF_RANGE);
    CHECK(count == 1U);
    memset(listbuf, 0, sizeof(listbuf));
    wr32(listbuf + 0, 4U);
    wr32(listbuf + 4, 4U);
    CHECK(nvme_parse_ns_list(listbuf, sizeof(listbuf), ids, 8U, &count) == NVME_CODEC_INVALID_ARGUMENT);
    memset(listbuf, 0, sizeof(listbuf));
    wr32(listbuf + 0, 0xFFFFFFFFU);
    CHECK(nvme_parse_ns_list(listbuf, sizeof(listbuf), ids, 8U, &count) == NVME_CODEC_INVALID_ARGUMENT);
    CHECK(nvme_parse_ns_list(listbuf, 3U, ids, 8U, &count) == NVME_CODEC_INVALID_ARGUMENT);
}

static void test_block_adapter(void) {
    section("block adapter: LBA/range/transfer/read-only validation and status mapping");

    uint8_t nsbuf[4096];
    uint32_t lbaf512 = 9U << 16;
    build_ns_fixture(nsbuf, 1000U, 1000U, 0U, 0U, 0U, lbaf512, 0U);
    nvme_namespace_info_t ns;
    CHECK(nvme_parse_namespace_identify(nsbuf, sizeof(nsbuf), 1U, NULL, 0U, &ns) == NVME_CODEC_OK);

    nvme_block_geometry_t geo;
    CHECK(nvme_block_geometry_from_ns(&geo, &ns, 2048U, false, true, false) == IO_STATUS_OK);
    CHECK(geo.nsid == 1U && geo.block_size == 512U && geo.block_count == 1000U);
    CHECK(geo.max_transfer_bytes == 2048U);
    CHECK(nvme_block_geometry_from_ns(&geo, &ns, 0U, false, true, false) == IO_STATUS_OK);
    CHECK(geo.max_transfer_bytes == NVME_DMA_PAGE_MAX);

    io_request_t req;
    memset(&req, 0, sizeof(req));
    req.id = 42U;
    req.device_id = 7U;
    req.opcode = IO_OP_READ;
    req.lba = 10U;
    req.block_count = 2U;
    nvme_block_op_t op;
    CHECK(nvme_block_prepare(&geo, &req, &op) == IO_STATUS_OK);
    CHECK(op.command.opcode == NVME_OP_NVM_READ);
    CHECK(op.lba == 10U && op.block_count == 2U && op.byte_length == 1024U);
    CHECK(op.command.nsid == 1U);
    CHECK((op.command.cdw12 & 0xFFFFU) == 1U);
    CHECK(op.request_id == 42U);

    uint8_t buf[1024];
    nvme_data_descriptor_t desc;
    CHECK(nvme_data_descriptor_init(&desc, buf, 0x20000000ULL, 0U, 1024U, 4096U) == NVME_CODEC_OK);
    CHECK(nvme_block_attach_dma(&op, &desc, 4096U) == IO_STATUS_OK);
    CHECK(op.command.prp1 == 0x20000000ULL);
    nvme_cmd_caps_t caps;
    memset(&caps, 0, sizeof(caps));
    caps.supported_commands = NVME_CMD_CAP_ALL_NVM;
    caps.max_transfer_bytes = 2048U;
    caps.min_page_size = 4096U;
    CHECK(nvme_cmd_validate(&op.command, &caps, 4096U) == NVME_CODEC_OK);
    CHECK(nvme_block_attach_dma(&op, &desc, 2048U) == IO_STATUS_INVALID_ARGUMENT);

    /* Write and read-only enforcement. */
    req.opcode = IO_OP_WRITE;
    CHECK(nvme_block_prepare(&geo, &req, &op) == IO_STATUS_OK);
    CHECK(op.command.opcode == NVME_OP_NVM_WRITE);
    geo.read_only = true;
    CHECK(nvme_block_prepare(&geo, &req, &op) == IO_STATUS_PERMISSION_DENIED);
    geo.read_only = false;

    /* Flush. */
    req.opcode = IO_OP_FLUSH;
    req.block_count = 0U;
    CHECK(nvme_block_prepare(&geo, &req, &op) == IO_STATUS_OK);
    CHECK(op.command.opcode == NVME_OP_NVM_FLUSH && op.byte_length == 0U);
    CHECK(nvme_block_attach_dma(&op, NULL, 4096U) == IO_STATUS_OK);
    geo.flush_supported = false;
    CHECK(nvme_block_prepare(&geo, &req, &op) == IO_STATUS_NOT_SUPPORTED);
    geo.flush_supported = true;

    /* Discard unsupported. */
    req.opcode = IO_OP_DISCARD;
    req.block_count = 1U;
    CHECK(nvme_block_prepare(&geo, &req, &op) == IO_STATUS_NOT_SUPPORTED);

    /* Namespace boundary and arithmetic checks. */
    geo.max_transfer_bytes = 2048U;
    req.opcode = IO_OP_READ;
    req.block_count = 1U;
    req.lba = 1000U;
    CHECK(nvme_block_prepare(&geo, &req, &op) == IO_STATUS_INVALID_ARGUMENT);
    req.lba = 999U;
    req.block_count = 2U;
    CHECK(nvme_block_prepare(&geo, &req, &op) == IO_STATUS_INVALID_ARGUMENT);
    req.lba = UINT64_MAX;
    req.block_count = 1U;
    CHECK(nvme_block_prepare(&geo, &req, &op) == IO_STATUS_INVALID_ARGUMENT);
    req.lba = 0U;
    req.block_count = 0U;
    CHECK(nvme_block_prepare(&geo, &req, &op) == IO_STATUS_INVALID_ARGUMENT);
    req.block_count = NVME_MAX_TRANSFER_BLOCKS + 1U;
    CHECK(nvme_block_prepare(&geo, &req, &op) == IO_STATUS_INVALID_ARGUMENT);
    req.block_count = 5U; /* 2560 > 2048 */
    CHECK(nvme_block_prepare(&geo, &req, &op) == IO_STATUS_INVALID_ARGUMENT);
    req.block_count = 4U; /* exact max */
    CHECK(nvme_block_prepare(&geo, &req, &op) == IO_STATUS_OK);
    CHECK(op.byte_length == 2048U);

    /* Descriptor length mismatch. */
    nvme_data_descriptor_t d2;
    CHECK(nvme_data_descriptor_init(&d2, buf, 0x20000000ULL, 0U, 1024U, 4096U) == NVME_CODEC_OK);
    CHECK(nvme_block_attach_dma(&op, &d2, 4096U) == IO_STATUS_INVALID_ARGUMENT);

    /* Status translation. */
    CHECK(nvme_status_to_io_status(NVME_SCT_GENERIC, NVME_SC_SUCCESS, false) == IO_STATUS_OK);
    CHECK(nvme_status_to_io_status(NVME_SCT_GENERIC, NVME_SC_INVALID_OPCODE, false) == IO_STATUS_NOT_SUPPORTED);
    CHECK(nvme_status_to_io_status(NVME_SCT_GENERIC, NVME_SC_INVALID_FIELD, false) == IO_STATUS_INVALID_ARGUMENT);
    CHECK(nvme_status_to_io_status(NVME_SCT_GENERIC, NVME_SC_DATA_TRANSFER_ERROR, false) == IO_STATUS_IO_ERROR);
    CHECK(nvme_status_to_io_status(NVME_SCT_GENERIC, NVME_SC_ABORTED_BY_REQUEST, false) == IO_STATUS_CANCELLED);
    CHECK(nvme_status_to_io_status(NVME_SCT_COMMAND_SPECIFIC, NVME_SC_LBA_OUT_OF_RANGE, false) == IO_STATUS_INVALID_ARGUMENT);
    CHECK(nvme_status_to_io_status(NVME_SCT_COMMAND_SPECIFIC, NVME_SC_CAPACITY_EXCEEDED, false) == IO_STATUS_INVALID_ARGUMENT);
    CHECK(nvme_status_to_io_status(NVME_SCT_COMMAND_SPECIFIC, NVME_SC_NAMESPACE_NOT_READY, false) == IO_STATUS_NOT_READY);
    CHECK(nvme_status_to_io_status(NVME_SCT_COMMAND_SPECIFIC, NVME_SC_WRITE_PROTECTED, false) == IO_STATUS_PERMISSION_DENIED);
    CHECK(nvme_status_to_io_status(NVME_SCT_MEDIA_ERROR, 0x80U, false) == IO_STATUS_IO_ERROR);
    CHECK(nvme_status_to_io_status(NVME_SCT_PATH_RELATED, 0x00U, false) == IO_STATUS_DEVICE_REMOVED);
}

int main(void) {
    printf("NVMe protocol/namespace/block tests\n");
    test_codec_layouts();
    test_command_validation();
    test_namespace_parsing();
    test_block_adapter();
    printf("PASS: %d sections\n", g_sections);
    return 0;
}
