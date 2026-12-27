#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "bharat/stacks/scpi/scpi.h"

static uint64_t g_clock_ns = 1000ULL;

static uint64_t fake_now_ns(void *ctx) {
    (void)ctx;
    g_clock_ns += 500ULL;
    return g_clock_ns;
}

int main(void) {
    bh_scpi_instr_t instr;
    char resp[BH_SCPI_MAX_RESP_LEN];

    bh_scpi_instr_init(&instr, "BharatOS,VirtLab-100,SN0001,1.0.0", fake_now_ns, NULL);

    /* 1. Invalid args rejected */
    assert(bh_scpi_process_line(NULL, "*IDN?", resp, sizeof(resp)) == -1);
    assert(bh_scpi_process_line(&instr, NULL, resp, sizeof(resp)) == -1);
    assert(bh_scpi_process_line(&instr, "*IDN?", NULL, sizeof(resp)) == -1);
    assert(bh_scpi_process_line(&instr, "*IDN?", resp, 0u) == -1);

    /* 2. IEEE 488.2 common commands */
    assert(bh_scpi_process_line(&instr, "*IDN?\r\n", resp, sizeof(resp)) > 0);
    assert(strcmp(resp, "BharatOS,VirtLab-100,SN0001,1.0.0") == 0);
    assert(bh_scpi_process_line(&instr, "*TST?", resp, sizeof(resp)) == 1 && strcmp(resp, "0") == 0);
    assert(bh_scpi_process_line(&instr, "*OPC?", resp, sizeof(resp)) == 1 && strcmp(resp, "1") == 0);
    assert(bh_scpi_process_line(&instr, "*ESR?", resp, sizeof(resp)) == 1 && strcmp(resp, "1") == 0);
    assert(bh_scpi_process_line(&instr, "*ESR?", resp, sizeof(resp)) == 1 && strcmp(resp, "0") == 0);

    /* 3. Case-insensitive short/long mnemonics & compound commands */
    assert(bh_scpi_process_line(&instr, "sOuRcE:vOlTaGe 5000;OUTP ON;MEAS:VOLT?;meas:curr?;measure:power?;MEAS:TEMP?", resp, sizeof(resp)) > 0);
    /* Load is 10 ohm -> 5000 mV, 500 mA, 2500 mW, 250 + 25 = 275 dC */
    assert(strcmp(resp, "5000;500;2500;275") == 0);

    /* Compliance limiting: set 20 V at 1000 mA into 10 ohm -> clamps to 10000 mV */
    assert(bh_scpi_process_line(&instr, "SOUR:VOLT 20000;SOUR:CURR 1000;MEAS:VOLT?", resp, sizeof(resp)) > 0);
    assert(strcmp(resp, "10000") == 0);

    /* 4. Data recording queries & ring buffer wrap-around */
    assert(bh_scpi_process_line(&instr, "DATA:COUN?", resp, sizeof(resp)) > 0 && strcmp(resp, "5") == 0);
    assert(bh_scpi_process_line(&instr, "DATA:LAST?", resp, sizeof(resp)) > 0);
    assert(strstr(resp, ",1,10000") != NULL);

    for (int i = 0; i < 80; i++) {
        bh_scpi_record_sample(&instr, BH_SCPI_CH_VOLTAGE_MV, i);
    }
    assert(instr.sample_count == BH_SCPI_MAX_SAMPLES);
    bh_scpi_sample_t oldest;
    bh_scpi_sample_t newest;
    assert(bh_scpi_get_sample(&instr, 0u, &oldest));
    assert(bh_scpi_get_sample(&instr, BH_SCPI_MAX_SAMPLES - 1u, &newest));
    assert(oldest.value == (80 - (int)BH_SCPI_MAX_SAMPLES));
    assert(newest.value == 79);
    assert(newest.timestamp_ns > oldest.timestamp_ns);
    assert(!bh_scpi_get_sample(&instr, BH_SCPI_MAX_SAMPLES, &newest));

    assert(bh_scpi_process_line(&instr, "DATA:CLE;DATA:COUN?", resp, sizeof(resp)) > 0 && strcmp(resp, "0") == 0);

    /* 5. Range/syntax/header errors and error queue FIFO */
    assert(bh_scpi_process_line(&instr, "SOUR:VOLT 99999", resp, sizeof(resp)) == 0);
    assert(bh_scpi_process_line(&instr, "SYST:ERR?", resp, sizeof(resp)) > 0);
    assert(strncmp(resp, "-222,", 5) == 0);

    assert(bh_scpi_process_line(&instr, "SOUR:VOLT abc", resp, sizeof(resp)) == 0);
    assert(bh_scpi_process_line(&instr, "SYST:ERR?", resp, sizeof(resp)) > 0);
    assert(strncmp(resp, "-224,", 5) == 0);

    assert(bh_scpi_process_line(&instr, "NO:SUCH:CMD?", resp, sizeof(resp)) == 0);
    assert(bh_scpi_process_line(&instr, "SYST:ERR?", resp, sizeof(resp)) > 0);
    assert(strncmp(resp, "-113,", 5) == 0);

    /* Empty queue returns 0,"No error" */
    assert(bh_scpi_process_line(&instr, "SYST:ERR?", resp, sizeof(resp)) > 0);
    assert(strcmp(resp, "0,\"No error\"") == 0);

    /* Oversized command line rejected safely */
    char long_cmd[BH_SCPI_MAX_CMD_LEN + 16u];
    memset(long_cmd, 'A', sizeof(long_cmd) - 1u);
    long_cmd[sizeof(long_cmd) - 1u] = '\0';
    assert(bh_scpi_process_line(&instr, long_cmd, resp, sizeof(resp)) == 0);
    assert(bh_scpi_process_line(&instr, "SYST:ERR?", resp, sizeof(resp)) > 0);
    assert(strncmp(resp, "-100,", 5) == 0);

    /* Error queue overflow emits -350 */
    for (size_t i = 0u; i < BH_SCPI_MAX_ERR_QUEUE + 3u; i++) {
        bh_scpi_push_error(&instr, BH_SCPI_ERR_SYNTAX, "Syntax error");
    }
    assert(instr.err_count == BH_SCPI_MAX_ERR_QUEUE);
    bh_scpi_error_t last_err = {0};
    for (size_t i = 0u; i < BH_SCPI_MAX_ERR_QUEUE; i++) {
        assert(bh_scpi_pop_error(&instr, &last_err));
    }
    assert(last_err.code == BH_SCPI_ERR_QUEUE_OVERFLOW);

    /* Reset & clear status */
    assert(bh_scpi_process_line(&instr, "*RST;*CLS;OUTP?;SOUR:VOLT?;SYST:ERR:COUN?", resp, sizeof(resp)) > 0);
    assert(strcmp(resp, "0;0;0") == 0);

    printf("PASS: test_scpi (IEEE 488.2, short/long, compliance, ring buffer, error queue)\n");
    return 0;
}
