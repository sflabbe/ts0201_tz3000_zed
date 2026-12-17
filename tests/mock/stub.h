/*
 * stub.h - control surface of the host stubs in stub.c.
 *
 * The stubs replace the SDK, the I2C driver and the ZCL attribute layer for
 * the acquisition and sensor suites. Only what the production code calls is
 * modelled; see tests/README.md for the limitations of the I2C model.
 */
#ifndef TESTS_MOCK_STUB_H
#define TESTS_MOCK_STUB_H

#include "app_main.h"

typedef struct {
    /* I2C model: a single CHT8305 at address 0x40. */
    int present;                 /* 0: every address scan fails */
    int read_fail_budget;        /* NAK this many reads, then succeed */
    int write_fail_budget;       /* NAK this many writes, then succeed */
    uint16_t raw_temp;           /* payload returned for a measurement read */
    uint16_t raw_hum;

    /* Call counters. */
    int n_scan;                  /* scan_i2c_addr() calls  */
    int n_i2c_init;              /* app_i2c_init() calls   */
    int n_i2c_read;              /* drv_i2c_read_series() that did not NAK */
    int n_i2c_write;             /* drv_i2c_write_series() that did not NAK */
    int n_delay;                 /* sleep_ms() calls       */
    int n_setattr;               /* zcl_setAttrVal() calls */
    int n_send;                  /* zcl_sendReportAttrsCmd() calls */
    int n_poll;                  /* app_setPollRate() calls */

    /* Last value published through zcl_setAttrVal(), per attribute. */
    int      temp_count;
    int16_t  temp_published;
    int      hum_count;
    uint16_t hum_published;

    u8 send_status;              /* status returned by zcl_sendReportAttrsCmd() */

    int binding;                 /* result of zb_bindingTblSearched() */
} stub_t;

extern stub_t g_stub;

void stub_reset(void);

#endif /* TESTS_MOCK_STUB_H */
