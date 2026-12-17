/*
 * sensor_test.c - CHT8305 measurement validity and recovery tests.
 *
 * Three layers, one binary:
 *   1. src/sensors/cht8305.c compiled unmodified, driven through its own
 *      read/write/delay callbacks, which the test implements.
 *   2. src/app_sensor.c compiled unmodified, linked with the same driver and
 *      the I2C stub in tests/mock/stub.c (a single CHT8305 at 0x40).
 *   3. src/app_on_off.c compiled unmodified, linked with the APS/ZCL command
 *      stub in tests/mock/stub.c, to check that no actuator command is derived
 *      from an invalid measurement.
 *
 * Case order matters: `dev` in cht8305.c is a file static, so the "read before
 * init" case must run before any successful initialisation, and the supply
 * latch in app_sensor.c outlives stub_reset(), so a case that needs the gate
 * open starts at a healthy level.
 *
 * Not simulated: the ADC itself (the supply is one integer in the stub), the
 * I2C bus (clock stretching, stuck lines, timing) and a real coordinator.
 */
#include "stub.h"
#include "result.h"

#include <stdio.h>

/********************************************************************** */
/* Layer 1: CHT8305 driver with a local device model                     */
/********************************************************************** */

typedef struct {
    int write_fail_budget;
    int read_fail_budget;
    int n_write;
    int n_read;
    int n_delay;
    int n_cfg_write;
    u8  cfg_write[4][2];
    u16 mid;
    u16 vid;
    u16 raw_temp;
    u16 raw_hum;
} device_t;

static device_t dev_model;

static void device_reset(void)
{
    memset(&dev_model, 0, sizeof(dev_model));
    dev_model.mid = CHT8305_MID;
    dev_model.vid = CHT8305_VID;
    dev_model.raw_temp = 0x8000;
    dev_model.raw_hum = 0x8000;
}

static int8_t device_read(uint16_t reg_addr, uint32_t reg_len, uint8_t *reg_data,
                          uint32_t len, cht8305_dev_t *dev)
{
    (void)reg_len;
    (void)dev;

    if (dev_model.read_fail_budget > 0) {
        dev_model.read_fail_budget--;
        return CHT8305_ERR_COMM_FAIL;
    }

    dev_model.n_read++;

    switch (reg_addr) {
    case CHT8305_REG_MID:
        reg_data[0] = (u8)(dev_model.mid >> 8);
        reg_data[1] = (u8)(dev_model.mid & 0xFF);
        break;
    case CHT8305_REG_VID:
        reg_data[0] = (u8)(dev_model.vid >> 8);
        reg_data[1] = (u8)(dev_model.vid & 0xFF);
        break;
    default:
        if (len >= 4) {
            reg_data[0] = (u8)(dev_model.raw_temp >> 8);
            reg_data[1] = (u8)(dev_model.raw_temp & 0xFF);
            reg_data[2] = (u8)(dev_model.raw_hum >> 8);
            reg_data[3] = (u8)(dev_model.raw_hum & 0xFF);
        }
        break;
    }

    return CHT8305_OK;
}

static int8_t device_write(uint16_t reg_addr, const uint8_t *reg_data, uint32_t len,
                           cht8305_dev_t *dev)
{
    (void)dev;

    if (dev_model.write_fail_budget > 0) {
        dev_model.write_fail_budget--;
        return CHT8305_ERR_COMM_FAIL;
    }

    dev_model.n_write++;

    if (reg_addr == CHT8305_REG_CFG && len == 2 &&
        dev_model.n_cfg_write < (int)(sizeof(dev_model.cfg_write) / 2)) {
        dev_model.cfg_write[dev_model.n_cfg_write][0] = reg_data[0];
        dev_model.cfg_write[dev_model.n_cfg_write][1] = reg_data[1];
        dev_model.n_cfg_write++;
    }

    return CHT8305_OK;
}

static void device_delay(uint32_t period)
{
    (void)period;
    dev_model.n_delay++;
}

static void device_attach(cht8305_dev_t *dev)
{
    memset(dev, 0, sizeof(*dev));
    dev->addr = CHT8305_I2C_ADDRESS;
    dev->read = device_read;
    dev->write = device_write;
    dev->delay = device_delay;
}

static void driver_cases(void)
{
    cht8305_dev_t dev;
    char detail[160];

    /* Must be the first case: no device has been registered yet. */
    t_check("sensor/cht8305: readSensor before init is refused", T_EXPECT_PASS,
            cht8305_readSensor() == CHT8305_ERR_DEV_NOT_FOUND, "ERR_DEV_NOT_FOUND");

    t_check("sensor/cht8305: init(NULL) is refused", T_EXPECT_PASS,
            cht8305_init(NULL) == CHT8305_ERR_DEV_NOT_FOUND, "ERR_DEV_NOT_FOUND");

    device_reset();
    device_attach(&dev);

    dev.addr = 0;
    int addr_ok = cht8305_init(&dev) == CHT8305_ERR_ADDR_NOT_FOUND;
    device_attach(&dev);
    dev.delay = NULL;
    int delay_ok = cht8305_init(&dev) == CHT8305_ERR_NULL_PTR;
    device_attach(&dev);
    dev.read = NULL;
    int read_ok = cht8305_init(&dev) == CHT8305_ERR_NULL_PTR;
    device_attach(&dev);
    dev.write = NULL;
    int write_ok = cht8305_init(&dev) == CHT8305_ERR_NULL_PTR;
    t_check("sensor/cht8305: init rejects address and NULL callbacks", T_EXPECT_PASS,
            addr_ok && delay_ok && read_ok && write_ok, "address, delay, read, write");

    /* Wrong device id: the chip must be rejected before it is configured. */
    device_reset();
    device_attach(&dev);
    dev_model.vid = 0x1234;
    int bad_id = cht8305_init(&dev);
    snprintf(detail, sizeof(detail), "status %d, config writes %d", bad_id,
             dev_model.n_cfg_write);
    t_check("sensor/cht8305: wrong device id is rejected", T_EXPECT_PASS,
            bad_id == CHT8305_ERR_ID && dev_model.n_cfg_write == 0, detail);

    /* Correct id: reset, then measurement mode, in that order. */
    device_reset();
    device_attach(&dev);
    int init_status = cht8305_init(&dev);
    snprintf(detail, sizeof(detail), "status %d, ids 0x%04x/0x%04x, cfg 0x%02x%02x 0x%02x%02x",
             init_status, dev_model.mid, dev_model.vid,
             dev_model.cfg_write[0][0], dev_model.cfg_write[0][1],
             dev_model.cfg_write[1][0], dev_model.cfg_write[1][1]);
    t_check("sensor/cht8305: init configures the device", T_EXPECT_PASS,
            init_status == CHT8305_OK && dev.id == 0x83055959 &&
            dev_model.n_cfg_write == 2 &&
            dev_model.cfg_write[0][0] == 0x90 && dev_model.cfg_write[0][1] == 0x00 &&
            dev_model.cfg_write[1][0] == 0x10 && dev_model.cfg_write[1][1] == 0x00 &&
            dev_model.n_delay == 2, detail);

    /* Success: one write, one burst read. */
    device_reset();
    device_attach(&dev);
    cht8305_init(&dev);
    dev_model.raw_temp = 0x1234;
    dev_model.raw_hum = 0x5678;
    int read_status = cht8305_readSensor();
    snprintf(detail, sizeof(detail), "status %d, raw 0x%04x/0x%04x", read_status,
             dev.raw_temp, dev.raw_hum);
    t_check("sensor/cht8305: a successful acquisition updates both values",
            T_EXPECT_PASS, read_status == CHT8305_OK && dev.raw_temp == 0x1234 &&
            dev.raw_hum == 0x5678, detail);

    /* Transient write failure: the driver retries three times. */
    device_reset();
    device_attach(&dev);
    cht8305_init(&dev);
    dev_model.write_fail_budget = 2;
    int writes_before = dev_model.n_write;
    int write_retry = cht8305_readSensor();
    snprintf(detail, sizeof(detail), "status %d after 2 refused writes, %d accepted",
             write_retry, dev_model.n_write - writes_before);
    t_check("sensor/cht8305: a transient write failure is retried", T_EXPECT_PASS,
            write_retry == CHT8305_OK && dev_model.n_write == writes_before + 1, detail);

    /* Persistent write failure. */
    device_reset();
    device_attach(&dev);
    cht8305_init(&dev);
    dev_model.write_fail_budget = 100;
    int write_fail = cht8305_readSensor();
    snprintf(detail, sizeof(detail), "status %d, writes accepted %d", write_fail,
             dev_model.n_write);
    t_check("sensor/cht8305: a persistent write failure is reported", T_EXPECT_PASS,
            write_fail == CHT8305_ERR_COMM_FAIL, detail);

    /* Transient read failure: the driver retries three times. */
    device_reset();
    device_attach(&dev);
    cht8305_init(&dev);
    dev_model.read_fail_budget = 2;
    int read_retry = cht8305_readSensor();
    snprintf(detail, sizeof(detail), "status %d after 2 refused reads", read_retry);
    t_check("sensor/cht8305: a transient read failure is retried", T_EXPECT_PASS,
            read_retry == CHT8305_OK, detail);

    /* Persistent read failure. */
    device_reset();
    device_attach(&dev);
    cht8305_init(&dev);
    dev_model.read_fail_budget = 100;
    int read_fail = cht8305_readSensor();
    snprintf(detail, sizeof(detail), "status %d, reads accepted %d", read_fail,
             dev_model.n_read);
    t_check("sensor/cht8305: a persistent read failure is reported", T_EXPECT_PASS,
            read_fail == CHT8305_ERR_COMM_FAIL, detail);

    /* Keeping the last raw values is acceptable: the status is the contract.
     * app_sensor_measurement() decides what to do with a failed acquisition. */
    device_reset();
    device_attach(&dev);
    cht8305_init(&dev);
    dev_model.raw_temp = 0x2345;
    dev_model.raw_hum = 0x3456;
    cht8305_readSensor();
    dev_model.read_fail_budget = 100;
    int failure = cht8305_readSensor();
    snprintf(detail, sizeof(detail),
             "after a failed acquisition: status %d, raw 0x%04x/0x%04x kept",
             failure, dev.raw_temp, dev.raw_hum);
    t_check("sensor/cht8305: a failed acquisition is reported and keeps the last raw values",
            T_EXPECT_PASS, failure == CHT8305_ERR_COMM_FAIL &&
            dev.raw_temp == 0x2345 && dev.raw_hum == 0x3456, detail);
}

/********************************************************************** */
/* Layer 2: measurement validity in src/app_sensor.c                     */
/********************************************************************** */

/* Raw 0x8000 is 42.50 C / 50.00 % in the production conversion. */
#define VALID_RAW_TEMP      0x8000
#define VALID_RAW_HUM       0x8000
#define VALID_TEMP          4250
#define VALID_HUM           5000

static void app_reset(void)
{
    stub_reset();
    memset(&reportingTab, 0, sizeof(reportingTab));
    config.read_sensors_period = DEFAULT_READ_SENSORS_PERIOD;
}

/* Fail one whole acquisition: the driver retries reads three times. */
static void fail_acquisition(void)
{
    g_stub.read_fail_budget = 3;
    app_sensor_measurement();
}

static void invalidate(void)
{
    fail_acquisition();
    fail_acquisition();
    fail_acquisition();
}

static void app_cases(void)
{
    char detail[192];

    /* Start-up: a successful init says nothing about the measurement. */
    app_reset();
    sensor_error_t init_status = app_sensor_init();
    snprintf(detail, sizeof(detail), "init %d, valid %d, attribute writes %d",
             init_status, app_sensor_measurement_valid(), g_stub.n_setattr);
    t_check("sensor/validity: a successful init does not establish a valid measurement",
            T_EXPECT_PASS, init_status == SENSOR_OK && !app_sensor_measurement_valid() &&
            g_stub.n_setattr == 0, detail);

    /* First valid acquisition. */
    app_reset();
    app_sensor_init();
    app_sensor_measurement();
    snprintf(detail, sizeof(detail), "valid %d, temperature %d, humidity %u",
             app_sensor_measurement_valid(), g_stub.temp_published, g_stub.hum_published);
    t_check("sensor/validity: a successful acquisition is valid", T_EXPECT_PASS,
            app_sensor_measurement_valid() && g_stub.temp_count == 1 &&
            g_stub.hum_count == 1 && g_stub.temp_published == VALID_TEMP &&
            g_stub.hum_published == VALID_HUM, detail);

    /* One failed acquisition: still valid, nothing is republished. */
    app_reset();
    app_sensor_init();
    app_sensor_measurement();
    fail_acquisition();
    snprintf(detail, sizeof(detail), "after one failure: valid %d, writes %d",
             app_sensor_measurement_valid(), g_stub.temp_count);
    t_check("sensor/validity: a single transient failure keeps the last valid measurement",
            T_EXPECT_PASS, app_sensor_measurement_valid() &&
            g_stub.temp_count == 1 && g_stub.hum_count == 1, detail);

    /* Two failures are below SENSOR_FAILURE_LIMIT. */
    app_reset();
    app_sensor_init();
    app_sensor_measurement();
    fail_acquisition();
    fail_acquisition();
    snprintf(detail, sizeof(detail), "after two failures: valid %d, writes %d",
             app_sensor_measurement_valid(), g_stub.temp_count);
    t_check("sensor/validity: consecutive failures below the limit keep validity",
            T_EXPECT_PASS, app_sensor_measurement_valid() && g_stub.temp_count == 1,
            detail);

    /* The third consecutive failure invalidates and publishes 0x8000/0xFFFF. */
    app_reset();
    app_sensor_init();
    app_sensor_measurement();
    invalidate();
    snprintf(detail, sizeof(detail),
             "after three failures: valid %d, temperature 0x%04x, humidity 0x%04x",
             app_sensor_measurement_valid(), (u16)g_stub.temp_published,
             g_stub.hum_published);
    t_check("sensor/validity: the third consecutive failure invalidates the measurement",
            T_EXPECT_PASS, !app_sensor_measurement_valid() && g_stub.temp_count == 2 &&
            g_stub.temp_published == SENSOR_TEMPERATURE_INVALID &&
            g_stub.hum_published == SENSOR_HUMIDITY_INVALID, detail);

    /* An invalid measurement must not be republished through a new offset. */
    {
        int writes_before = g_stub.temp_count;

        config.temperature_offset = 100;
        app_sensor_set_temperature();
        config.humidity_offset = 100;
        app_sensor_set_humidity();
        snprintf(detail, sizeof(detail), "offset change while invalid: %d writes",
                 g_stub.temp_count - writes_before);
        t_check("sensor/validity: an offset change cannot republish obsolete values",
                T_EXPECT_PASS, g_stub.temp_count == writes_before, detail);
    }

    /* A raw value retained across a failed acquisition is not fresh. Below the
     * recovery threshold the measurement is still valid, so only the failure
     * count can tell the two apart. */
    app_reset();
    app_sensor_init();
    app_sensor_measurement();
    int fresh_writes = g_stub.temp_count;
    fail_acquisition();
    config.temperature_offset = 100;
    app_sensor_set_temperature();
    int after_first_write = g_stub.temp_count;
    fail_acquisition();
    app_sensor_set_temperature();
    snprintf(detail, sizeof(detail), "writes %d -> %d -> %d",
             fresh_writes, after_first_write, g_stub.temp_count);
    t_check("sensor/validity: an offset change after a failed acquisition republishes nothing",
            T_EXPECT_PASS, after_first_write == fresh_writes &&
            g_stub.temp_count == fresh_writes, detail);

    /* One successful acquisition makes the retained values current again. */
    app_sensor_measurement();
    app_sensor_set_temperature();
    snprintf(detail, sizeof(detail), "writes %d, published %d",
             g_stub.temp_count, g_stub.temp_published);
    t_check("sensor/validity: a fresh acquisition lets the offset apply again",
            T_EXPECT_PASS, g_stub.temp_count == fresh_writes + 2 &&
            g_stub.temp_published == VALID_TEMP + 100, detail);

    /* A valid measurement is still republished when the offset changes. */
    app_reset();
    app_sensor_init();
    app_sensor_measurement();
    config.temperature_offset = 100;
    app_sensor_set_temperature();
    snprintf(detail, sizeof(detail), "offset +1.00 C applied to %d -> %d",
             VALID_TEMP, g_stub.temp_published);
    t_check("sensor/validity: an offset change updates a valid measurement",
            T_EXPECT_PASS, g_stub.temp_count == 2 &&
            g_stub.temp_published == VALID_TEMP + 100, detail);

    /* Unchanged but valid: no invalidation and no loss of validity. */
    app_reset();
    app_sensor_init();
    app_sensor_measurement();
    app_sensor_measurement();
    snprintf(detail, sizeof(detail), "two identical acquisitions: valid %d, temperature %d, writes %d",
             app_sensor_measurement_valid(), g_stub.temp_published, g_stub.temp_count);
    t_check("sensor/validity: repeated identical valid measurements stay valid",
            T_EXPECT_PASS, app_sensor_measurement_valid() && g_stub.temp_count == 2 &&
            g_stub.temp_published == VALID_TEMP, detail);

    /* Nothing is published before the first successful acquisition. */
    app_reset();
    g_stub.present = 0;
    sensor_error_t absent_init = app_sensor_init();
    app_sensor_set_temperature();
    app_sensor_set_humidity();
    app_sensor_measurement();
    snprintf(detail, sizeof(detail), "init %d, valid %d, writes %d",
             absent_init, app_sensor_measurement_valid(), g_stub.n_setattr);
    t_check("sensor/validity: nothing is published before the first valid acquisition",
            T_EXPECT_PASS, absent_init != SENSOR_OK && !app_sensor_measurement_valid() &&
            g_stub.n_setattr == 0, detail);

    /* Failed reinitialisation: the device is gone, one attempt per acquisition. */
    app_reset();
    app_sensor_init();
    app_sensor_measurement();
    invalidate();
    g_stub.present = 0;
    int scans_before = g_stub.n_scan;
    for (int i = 0; i < 5; i++) {
        app_sensor_measurement();
    }
    snprintf(detail, sizeof(detail),
             "5 acquisitions: scans %d -> %d, valid %d, writes %d",
             scans_before, g_stub.n_scan, app_sensor_measurement_valid(),
             g_stub.temp_count);
    t_check("sensor/recovery: a failed reinitialisation keeps the measurement invalid",
            T_EXPECT_PASS, !app_sensor_measurement_valid() &&
            g_stub.n_scan == scans_before + 5 * 12 && g_stub.temp_count == 2, detail);

    /* Persistent communication failure: one bounded init attempt per
     * acquisition, never a retry loop inside one acquisition. */
    app_reset();
    app_sensor_init();
    app_sensor_measurement();
    invalidate();
    g_stub.read_fail_budget = 1000;
    int scans_ok = g_stub.n_scan;
    int writes_ok = g_stub.temp_count;
    for (int i = 0; i < 10; i++) {
        app_sensor_measurement();
    }
    snprintf(detail, sizeof(detail),
             "10 acquisitions: %d init attempts, %d writes, valid %d",
             g_stub.n_scan - scans_ok, g_stub.temp_count - writes_ok,
             app_sensor_measurement_valid());
    t_check("sensor/recovery: persistent failure retries once per acquisition",
            T_EXPECT_PASS, g_stub.n_scan == scans_ok + 10 &&
            g_stub.temp_count == writes_ok && !app_sensor_measurement_valid(), detail);

    /* Recovery: the device answers again. */
    app_reset();
    app_sensor_init();
    app_sensor_measurement();
    invalidate();
    g_stub.read_fail_budget = 0;
    g_stub.raw_temp = VALID_RAW_TEMP;
    g_stub.raw_hum = VALID_RAW_HUM;
    app_sensor_measurement();
    snprintf(detail, sizeof(detail),
             "after recovery: valid %d, temperature %d, humidity %u",
             app_sensor_measurement_valid(), g_stub.temp_published, g_stub.hum_published);
    t_check("sensor/recovery: a successful acquisition restores validity", T_EXPECT_PASS,
            app_sensor_measurement_valid() && g_stub.temp_published == VALID_TEMP &&
            g_stub.hum_published == VALID_HUM, detail);
}

/********************************************************************** */
/* Layer 3: autonomous On/Off control must ignore invalid measurements   */
/********************************************************************** */

static void onoff_bind(u8 ep)
{
    aps_binding_entry_t *entry = bindTblEntryGet();

    for (int i = 0; i < APS_BINDING_TABLE_NUM; i++) {
        if (!entry[i].used) {
            entry[i].used = 1;
            entry[i].clusterId = ZCL_CLUSTER_GEN_ON_OFF;
            entry[i].srcEp = ep;
            entry[i].dstAddrMode = APS_SHORT_GROUPADDR_NOEP;
            entry[i].groupAddr = 0x1234;
            return;
        }
    }
}

static void onoff_reset(void)
{
    stub_reset();
    repeat_timer_stop();                        /* clears sw_onoff and timers */
    config.read_sensors_period = DEFAULT_READ_SENSORS_PERIOD;
}

static void onoff_cases(void)
{
    char detail[160];

    /* Power-on state: temperature 0x8000, control enabled. */
    onoff_reset();
    onoff_bind(APP_ENDPOINT1);
    config.temperature_onoff = 1;
    g_zcl_temperatureAttrs.temperature_onoff_high = 2500;
    g_zcl_onOffSwitchCfgAttrs[0].switchActions = ZCL_SWITCH_ACTION_ON_OFF;
    proc_temp_hum_onoff();
    snprintf(detail, sizeof(detail), "value 0x%04x, commands %d",
             (u16)g_zcl_temperatureAttrs.value, g_stub.n_onoff_cmd);
    t_check("sensor/onoff: the power-on invalid temperature commands nothing",
            T_EXPECT_PASS, g_stub.n_onoff_cmd == 0, detail);

    /* Same for humidity. */
    onoff_reset();
    onoff_bind(APP_ENDPOINT2);
    config.humidity_onoff = 1;
    g_zcl_humidityAttrs.humidity_onoff_high = 6000;
    g_zcl_onOffSwitchCfgAttrs[1].switchActions = ZCL_SWITCH_ACTION_ON_OFF;
    proc_temp_hum_onoff();
    snprintf(detail, sizeof(detail), "value 0x%04x, commands %d",
             g_zcl_humidityAttrs.value, g_stub.n_onoff_cmd);
    t_check("sensor/onoff: an invalid humidity commands nothing", T_EXPECT_PASS,
            g_stub.n_onoff_cmd == 0, detail);

    /* Valid measurements keep the existing behaviour. */
    onoff_reset();
    onoff_bind(APP_ENDPOINT1);
    config.temperature_onoff = 1;
    g_zcl_temperatureAttrs.value = 2000;        /* 20.00 C */
    g_zcl_temperatureAttrs.temperature_onoff_high = 2500;
    g_zcl_onOffSwitchCfgAttrs[0].switchActions = ZCL_SWITCH_ACTION_ON_OFF;
    proc_temp_hum_onoff();
    snprintf(detail, sizeof(detail), "20.00 C: commands %d, last %d on ep %d",
             g_stub.n_onoff_cmd, g_stub.last_onoff_cmd, g_stub.last_onoff_ep);
    t_check("sensor/onoff: a valid temperature still commands", T_EXPECT_PASS,
            g_stub.n_onoff_cmd == 1 && g_stub.last_onoff_cmd == ZCL_CMD_ONOFF_ON &&
            g_stub.last_onoff_ep == APP_ENDPOINT1, detail);

    onoff_reset();
    onoff_bind(APP_ENDPOINT2);
    config.humidity_onoff = 1;
    g_zcl_humidityAttrs.value = 5000;           /* 50.00 % */
    g_zcl_humidityAttrs.humidity_onoff_high = 6000;
    g_zcl_onOffSwitchCfgAttrs[1].switchActions = ZCL_SWITCH_ACTION_ON_OFF;
    proc_temp_hum_onoff();
    snprintf(detail, sizeof(detail), "50.00 %%: commands %d, last %d on ep %d",
             g_stub.n_onoff_cmd, g_stub.last_onoff_cmd, g_stub.last_onoff_ep);
    t_check("sensor/onoff: a valid humidity still commands", T_EXPECT_PASS,
            g_stub.n_onoff_cmd == 1 && g_stub.last_onoff_cmd == ZCL_CMD_ONOFF_ON &&
            g_stub.last_onoff_ep == APP_ENDPOINT2, detail);

    /* One device: an invalid temperature must not suppress humidity control. */
    onoff_reset();
    onoff_bind(APP_ENDPOINT1);
    onoff_bind(APP_ENDPOINT2);
    g_stub.one_device = 1;
    config.temperature_onoff = 1;
    config.humidity_onoff = 1;
    g_zcl_temperatureAttrs.value = SENSOR_TEMPERATURE_INVALID;
    g_zcl_humidityAttrs.value = 5000;
    g_zcl_humidityAttrs.humidity_onoff_high = 6000;
    g_zcl_onOffSwitchCfgAttrs[1].switchActions = ZCL_SWITCH_ACTION_ON_OFF;
    proc_temp_hum_onoff();
    snprintf(detail, sizeof(detail), "commands %d, last %d on ep %d",
             g_stub.n_onoff_cmd, g_stub.last_onoff_cmd, g_stub.last_onoff_ep);
    t_check("sensor/onoff: one device, invalid temperature, valid humidity",
            T_EXPECT_PASS, g_stub.n_onoff_cmd == 1 &&
            g_stub.last_onoff_cmd == ZCL_CMD_ONOFF_ON &&
            g_stub.last_onoff_ep == APP_ENDPOINT2, detail);

    /* One device, both invalid: no command at all. */
    onoff_reset();
    onoff_bind(APP_ENDPOINT1);
    onoff_bind(APP_ENDPOINT2);
    g_stub.one_device = 1;
    config.temperature_onoff = 1;
    config.humidity_onoff = 1;
    g_zcl_temperatureAttrs.value = SENSOR_TEMPERATURE_INVALID;
    g_zcl_humidityAttrs.value = SENSOR_HUMIDITY_INVALID;
    proc_temp_hum_onoff();
    snprintf(detail, sizeof(detail), "commands %d", g_stub.n_onoff_cmd);
    t_check("sensor/onoff: one device, both invalid, commands nothing", T_EXPECT_PASS,
            g_stub.n_onoff_cmd == 0, detail);

    /* The repeat command timer is stopped while the measurement is invalid. */
    onoff_reset();
    onoff_bind(APP_ENDPOINT1);
    config.temperature_onoff = 1;
    config.repeat_cmd = 1;
    g_zcl_temperatureAttrs.value = 2000;
    g_zcl_temperatureAttrs.temperature_onoff_high = 2500;
    g_zcl_onOffSwitchCfgAttrs[0].switchActions = ZCL_SWITCH_ACTION_ON_OFF;
    proc_temp_hum_onoff();
    int posted = g_stub.n_timer_post;
    int commands = g_stub.n_onoff_cmd;
    int cancelled = g_stub.n_timer_cancel;
    g_zcl_temperatureAttrs.value = SENSOR_TEMPERATURE_INVALID;
    proc_temp_hum_onoff();
    snprintf(detail, sizeof(detail),
             "timer armed %d, cancelled %d -> %d, commands %d -> %d",
             posted, cancelled, g_stub.n_timer_cancel, commands, g_stub.n_onoff_cmd);
    t_check("sensor/onoff: invalidation stops the repeat command timer", T_EXPECT_PASS,
            posted >= 1 && g_stub.n_timer_cancel == cancelled + 1 &&
            g_stub.n_onoff_cmd == commands, detail);

    /* Recovery: valid data commands again. */
    onoff_reset();
    onoff_bind(APP_ENDPOINT1);
    config.temperature_onoff = 1;
    g_zcl_temperatureAttrs.value = 2000;
    g_zcl_temperatureAttrs.temperature_onoff_high = 2500;
    g_zcl_onOffSwitchCfgAttrs[0].switchActions = ZCL_SWITCH_ACTION_ON_OFF;
    proc_temp_hum_onoff();
    g_zcl_temperatureAttrs.value = SENSOR_TEMPERATURE_INVALID;
    proc_temp_hum_onoff();
    int commands_while_invalid = g_stub.n_onoff_cmd;
    g_zcl_temperatureAttrs.value = 3000;        /* above the high threshold */
    proc_temp_hum_onoff();
    snprintf(detail, sizeof(detail),
             "after recovery: commands %d -> %d, last %d",
             commands_while_invalid, g_stub.n_onoff_cmd, g_stub.last_onoff_cmd);
    t_check("sensor/onoff: control resumes when the measurement is valid again",
            T_EXPECT_PASS, g_stub.n_onoff_cmd == commands_while_invalid + 1 &&
            g_stub.last_onoff_cmd == ZCL_CMD_ONOFF_OFF, detail);

    /* F02.1 reproduction: combined control used to re-arm the repeat timer it
     * had just cancelled, so the surviving timer sent a command derived from an
     * invalid measurement. Temperature is the only enabled channel. */
    onoff_reset();
    onoff_bind(APP_ENDPOINT1);
    onoff_bind(APP_ENDPOINT2);
    g_stub.one_device = 1;
    config.temperature_onoff = 1;
    config.repeat_cmd = 1;
    g_zcl_temperatureAttrs.value = 2000;
    g_zcl_temperatureAttrs.temperature_onoff_high = 2500;
    g_zcl_onOffSwitchCfgAttrs[0].switchActions = ZCL_SWITCH_ACTION_ON_OFF;
    proc_temp_hum_onoff();
    int sh_t_posts = g_stub.n_timer_post;
    int sh_t_cmds = g_stub.n_onoff_cmd;
    int sh_t_cancels = g_stub.n_timer_cancel;
    g_zcl_temperatureAttrs.value = SENSOR_TEMPERATURE_INVALID;
    proc_temp_hum_onoff();
    snprintf(detail, sizeof(detail),
             "armed %d -> %d, cancelled %d -> %d, commands %d -> %d",
             sh_t_posts, g_stub.n_timer_post, sh_t_cancels, g_stub.n_timer_cancel,
             sh_t_cmds, g_stub.n_onoff_cmd);
    t_check("sensor/onoff: shared actuator, temperature valid to invalid", T_EXPECT_PASS,
            sh_t_posts == 1 && sh_t_cmds == 1 &&
            g_stub.n_timer_post == sh_t_posts && g_stub.n_onoff_cmd == sh_t_cmds &&
            g_stub.n_timer_cancel == sh_t_cancels + 1, detail);

    /* Same for humidity as the only enabled channel. */
    onoff_reset();
    onoff_bind(APP_ENDPOINT1);
    onoff_bind(APP_ENDPOINT2);
    g_stub.one_device = 1;
    config.humidity_onoff = 1;
    config.repeat_cmd = 1;
    g_zcl_humidityAttrs.value = 5000;
    g_zcl_humidityAttrs.humidity_onoff_high = 6000;
    g_zcl_onOffSwitchCfgAttrs[1].switchActions = ZCL_SWITCH_ACTION_ON_OFF;
    proc_temp_hum_onoff();
    int sh_h_posts = g_stub.n_timer_post;
    int sh_h_cmds = g_stub.n_onoff_cmd;
    int sh_h_cancels = g_stub.n_timer_cancel;
    g_zcl_humidityAttrs.value = SENSOR_HUMIDITY_INVALID;
    proc_temp_hum_onoff();
    snprintf(detail, sizeof(detail),
             "armed %d -> %d, cancelled %d -> %d, commands %d -> %d",
             sh_h_posts, g_stub.n_timer_post, sh_h_cancels, g_stub.n_timer_cancel,
             sh_h_cmds, g_stub.n_onoff_cmd);
    t_check("sensor/onoff: shared actuator, humidity valid to invalid", T_EXPECT_PASS,
            sh_h_posts == 1 && sh_h_cmds == 1 &&
            g_stub.n_timer_post == sh_h_posts && g_stub.n_onoff_cmd == sh_h_cmds &&
            g_stub.n_timer_cancel == sh_h_cancels + 1, detail);

    /* Both channels enabled, one of them invalid: the invalid channel must not
     * suppress the valid one, and the armed timer must be the valid one's. */
    onoff_reset();
    onoff_bind(APP_ENDPOINT1);
    onoff_bind(APP_ENDPOINT2);
    g_stub.one_device = 1;
    config.temperature_onoff = 1;
    config.humidity_onoff = 1;
    config.repeat_cmd = 1;
    g_zcl_temperatureAttrs.value = SENSOR_TEMPERATURE_INVALID;
    g_zcl_humidityAttrs.value = 5000;
    g_zcl_humidityAttrs.humidity_onoff_high = 6000;
    g_zcl_onOffSwitchCfgAttrs[1].switchActions = ZCL_SWITCH_ACTION_ON_OFF;
    proc_temp_hum_onoff();
    int mix_posts = g_stub.n_timer_post;
    int mix_cmds = g_stub.n_onoff_cmd;
    ev_timer_event_t *mix_evt = stub_timer_entry(0);
    s32 (*mix_cb)(void *) = mix_evt ? mix_evt->cb : NULL;
    s32 mix_rc = mix_cb ? mix_cb(mix_evt->data) : 1;
    snprintf(detail, sizeof(detail),
             "armed %d, commands %d -> %d, repeat %d on ep %d",
             mix_posts, mix_cmds, g_stub.n_onoff_cmd, mix_rc, g_stub.last_onoff_ep);
    t_check("sensor/onoff: shared actuator, invalid temperature keeps humidity control",
            T_EXPECT_PASS, mix_posts == 1 && mix_cmds == 1 && mix_cb != NULL &&
            mix_rc == 0 && g_stub.n_onoff_cmd == mix_cmds + 1 &&
            g_stub.last_onoff_cmd == ZCL_CMD_ONOFF_ON &&
            g_stub.last_onoff_ep == APP_ENDPOINT2, detail);

    /* Both channels invalid after both had controlled the shared actuator. */
    onoff_reset();
    onoff_bind(APP_ENDPOINT1);
    onoff_bind(APP_ENDPOINT2);
    g_stub.one_device = 1;
    config.temperature_onoff = 1;
    config.humidity_onoff = 1;
    config.repeat_cmd = 1;
    g_zcl_temperatureAttrs.value = 2000;
    g_zcl_temperatureAttrs.temperature_onoff_high = 2500;
    g_zcl_humidityAttrs.value = 5000;
    g_zcl_humidityAttrs.humidity_onoff_high = 6000;
    g_zcl_onOffSwitchCfgAttrs[0].switchActions = ZCL_SWITCH_ACTION_ON_OFF;
    g_zcl_onOffSwitchCfgAttrs[1].switchActions = ZCL_SWITCH_ACTION_ON_OFF;
    proc_temp_hum_onoff();
    int both_cmds = g_stub.n_onoff_cmd;
    int both_posts = g_stub.n_timer_post;
    int both_cancels = g_stub.n_timer_cancel;
    g_zcl_temperatureAttrs.value = SENSOR_TEMPERATURE_INVALID;
    g_zcl_humidityAttrs.value = SENSOR_HUMIDITY_INVALID;
    proc_temp_hum_onoff();
    snprintf(detail, sizeof(detail),
             "commands %d -> %d, armed %d -> %d, cancelled %d -> %d",
             both_cmds, g_stub.n_onoff_cmd, both_posts, g_stub.n_timer_post,
             both_cancels, g_stub.n_timer_cancel);
    t_check("sensor/onoff: shared actuator, both invalid, nothing is repeated",
            T_EXPECT_PASS, both_cmds == 2 && g_stub.n_onoff_cmd == both_cmds &&
            g_stub.n_timer_post == both_posts &&
            g_stub.n_timer_cancel > both_cancels, detail);

    /* The repeat callbacks themselves refuse an invalid measurement. */
    onoff_reset();
    onoff_bind(APP_ENDPOINT1);
    config.temperature_onoff = 1;
    config.repeat_cmd = 1;
    g_zcl_temperatureAttrs.value = 2000;
    g_zcl_temperatureAttrs.temperature_onoff_high = 2500;
    g_zcl_onOffSwitchCfgAttrs[0].switchActions = ZCL_SWITCH_ACTION_ON_OFF;
    proc_temp_hum_onoff();
    ev_timer_event_t *t_evt = stub_timer_entry(0);
    s32 (*t_cb)(void *) = t_evt ? t_evt->cb : NULL;
    void *t_arg = t_evt ? t_evt->data : NULL;
    g_zcl_temperatureAttrs.value = SENSOR_TEMPERATURE_INVALID;
    int t_cmds = g_stub.n_onoff_cmd;
    s32 t_rc = t_cb ? t_cb(t_arg) : 0;
    snprintf(detail, sizeof(detail), "callback returned %d, commands %d -> %d",
             t_rc, t_cmds, g_stub.n_onoff_cmd);
    t_check("sensor/onoff: the temperature repeat callback refuses invalid data",
            T_EXPECT_PASS, t_cb != NULL && t_rc == -1 && g_stub.n_onoff_cmd == t_cmds,
            detail);

    onoff_reset();
    onoff_bind(APP_ENDPOINT2);
    config.humidity_onoff = 1;
    config.repeat_cmd = 1;
    g_zcl_humidityAttrs.value = 5000;
    g_zcl_humidityAttrs.humidity_onoff_high = 6000;
    g_zcl_onOffSwitchCfgAttrs[1].switchActions = ZCL_SWITCH_ACTION_ON_OFF;
    proc_temp_hum_onoff();
    ev_timer_event_t *h_evt = stub_timer_entry(0);
    s32 (*h_cb)(void *) = h_evt ? h_evt->cb : NULL;
    void *h_arg = h_evt ? h_evt->data : NULL;
    g_zcl_humidityAttrs.value = SENSOR_HUMIDITY_INVALID;
    int h_cmds = g_stub.n_onoff_cmd;
    s32 h_rc = h_cb ? h_cb(h_arg) : 0;
    snprintf(detail, sizeof(detail), "callback returned %d, commands %d -> %d",
             h_rc, h_cmds, g_stub.n_onoff_cmd);
    t_check("sensor/onoff: the humidity repeat callback refuses invalid data",
            T_EXPECT_PASS, h_cb != NULL && h_rc == -1 && g_stub.n_onoff_cmd == h_cmds,
            detail);

    /* Recovery without a threshold crossing: the value stays inside the
     * hysteresis band, so no state change happens and only the repeat resumes. */
    onoff_reset();
    onoff_bind(APP_ENDPOINT1);
    onoff_bind(APP_ENDPOINT2);
    g_stub.one_device = 1;
    config.temperature_onoff = 1;
    config.repeat_cmd = 1;
    g_zcl_temperatureAttrs.value = 2000;
    g_zcl_temperatureAttrs.temperature_onoff_high = 2500;
    g_zcl_onOffSwitchCfgAttrs[0].switchActions = ZCL_SWITCH_ACTION_ON_OFF;
    proc_temp_hum_onoff();
    g_zcl_temperatureAttrs.value = SENSOR_TEMPERATURE_INVALID;
    proc_temp_hum_onoff();
    int rec_cmds = g_stub.n_onoff_cmd;
    int rec_posts = g_stub.n_timer_post;
    g_zcl_temperatureAttrs.value = 1950;
    proc_temp_hum_onoff();
    ev_timer_event_t *rec_evt = stub_timer_entry(0);
    s32 (*rec_cb)(void *) = rec_evt ? rec_evt->cb : NULL;
    s32 rec_rc = rec_cb ? rec_cb(rec_evt->data) : 1;
    snprintf(detail, sizeof(detail),
             "commands %d -> %d, armed %d -> %d, repeat %d on ep %d",
             rec_cmds, g_stub.n_onoff_cmd, rec_posts, g_stub.n_timer_post,
             rec_rc, g_stub.last_onoff_ep);
    t_check("sensor/onoff: shared actuator, repeats resume after recovery in band",
            T_EXPECT_PASS, rec_cb != NULL && rec_rc == 0 &&
            g_stub.n_onoff_cmd == rec_cmds + 1 &&
            g_stub.n_timer_post == rec_posts + 1 &&
            g_stub.last_onoff_cmd == ZCL_CMD_ONOFF_ON &&
            g_stub.last_onoff_ep == APP_ENDPOINT1, detail);

    /* The same, with the two endpoints on separate devices. */
    onoff_reset();
    onoff_bind(APP_ENDPOINT1);
    config.temperature_onoff = 1;
    config.repeat_cmd = 1;
    g_zcl_temperatureAttrs.value = 2000;
    g_zcl_temperatureAttrs.temperature_onoff_high = 2500;
    g_zcl_onOffSwitchCfgAttrs[0].switchActions = ZCL_SWITCH_ACTION_ON_OFF;
    proc_temp_hum_onoff();
    g_zcl_temperatureAttrs.value = SENSOR_TEMPERATURE_INVALID;
    proc_temp_hum_onoff();
    int sep_cmds = g_stub.n_onoff_cmd;
    int sep_posts = g_stub.n_timer_post;
    g_zcl_temperatureAttrs.value = 1950;
    proc_temp_hum_onoff();
    ev_timer_event_t *sep_evt = stub_timer_entry(0);
    s32 (*sep_cb)(void *) = sep_evt ? sep_evt->cb : NULL;
    s32 sep_rc = sep_cb ? sep_cb(sep_evt->data) : 1;
    snprintf(detail, sizeof(detail),
             "commands %d -> %d, armed %d -> %d, repeat %d on ep %d",
             sep_cmds, g_stub.n_onoff_cmd, sep_posts, g_stub.n_timer_post,
             sep_rc, g_stub.last_onoff_ep);
    t_check("sensor/onoff: separate devices, repeats resume after recovery in band",
            T_EXPECT_PASS, sep_cb != NULL && sep_rc == 0 &&
            g_stub.n_onoff_cmd == sep_cmds + 1 &&
            g_stub.n_timer_post == sep_posts + 1 &&
            g_stub.last_onoff_cmd == ZCL_CMD_ONOFF_ON &&
            g_stub.last_onoff_ep == APP_ENDPOINT1, detail);

    t_blocked("sensor/integration: how Zigbee2MQTT renders 0x8000/0xFFFF",
              "requires a running coordinator; expected per ZCL is 'unknown', "
              "not testable on the host");
}

/* What executing the armed repeat timers produced. `armed` and `commands` are
 * counted separately: -1 from run_repeat_timer() alone cannot tell "no command",
 * "two commands" and "one command of value -1" apart. */
typedef struct {
    int armed;                  /* timers live before execution */
    int commands;               /* commands transmitted by executing them */
    u8  cmd;                    /* last transmitted command */
    u8  ep;
} repeat_result_t;

static repeat_result_t run_repeat(void)
{
    repeat_result_t r = { 0, 0, 0, 0 };
    int before = g_stub.n_onoff_cmd;

    for (int i = 0; stub_timer_entry(i); i++) {
        ev_timer_event_t *evt = stub_timer_entry(i);

        if (!evt->used || !evt->cb) {
            continue;
        }

        r.armed++;
        evt->cb(evt->data);
    }

    r.commands = g_stub.n_onoff_cmd - before;
    r.cmd = g_stub.last_onoff_cmd;
    r.ep = g_stub.last_onoff_ep;

    return r;
}

/* Execute the single armed repeat timer. Returns the command it transmitted,
 * or -1 when no timer was armed or no command came out of it. */
static int run_repeat_timer(u8 *ep)
{
    repeat_result_t r = run_repeat();

    *ep = 0;

    if (r.armed != 1 || r.commands != 1) {
        return -1;
    }

    *ep = r.ep;

    return r.cmd;
}

/* Separate actuators (F02.2 A): each channel keeps its own demand, so the repeat
 * has to resume after an outage in the ON and in the OFF state. */
static void separate_recovery_cases(void)
{
    static const struct {
        const char *label;
        u8   ep;
        u8   is_temp;
        int  value;
        u8   cmd;
    } cases[] = {
        { "temperature ON",  APP_ENDPOINT1, 1, 2000, ZCL_CMD_ONOFF_ON  },
        { "temperature OFF", APP_ENDPOINT1, 1, 2600, ZCL_CMD_ONOFF_OFF },
        { "humidity ON",     APP_ENDPOINT2, 0, 5000, ZCL_CMD_ONOFF_ON  },
        { "humidity OFF",    APP_ENDPOINT2, 0, 7000, ZCL_CMD_ONOFF_OFF },
    };
    char name[96];
    char row[176];

    for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        onoff_reset();
        onoff_bind(cases[i].ep);
        config.temperature_onoff = cases[i].is_temp ? 1 : 0;
        config.humidity_onoff = cases[i].is_temp ? 0 : 1;
        config.repeat_cmd = 1;
        g_stub.one_device = 0;
        g_zcl_temperatureAttrs.temperature_onoff_high = 2500;
        g_zcl_temperatureAttrs.temperature_onoff_low = 1800;
        g_zcl_humidityAttrs.humidity_onoff_high = 6000;
        g_zcl_humidityAttrs.humidity_onoff_low = 4000;
        g_zcl_onOffSwitchCfgAttrs[0].switchActions = ZCL_SWITCH_ACTION_ON_OFF;
        g_zcl_onOffSwitchCfgAttrs[1].switchActions = ZCL_SWITCH_ACTION_ON_OFF;

        if (cases[i].is_temp) g_zcl_temperatureAttrs.value = (int16_t)cases[i].value;
        else g_zcl_humidityAttrs.value = (uint16_t)cases[i].value;
        proc_temp_hum_onoff();
        int commands = g_stub.n_onoff_cmd;

        if (cases[i].is_temp) g_zcl_temperatureAttrs.value = SENSOR_TEMPERATURE_INVALID;
        else g_zcl_humidityAttrs.value = SENSOR_HUMIDITY_INVALID;
        proc_temp_hum_onoff();
        int posts = g_stub.n_timer_post;

        if (cases[i].is_temp) g_zcl_temperatureAttrs.value = (int16_t)cases[i].value;
        else g_zcl_humidityAttrs.value = (uint16_t)cases[i].value;
        proc_temp_hum_onoff();
        u8 ep = 0;
        int cmd = run_repeat_timer(&ep);

        snprintf(name, sizeof(name), "sensor/onoff: separate actuator, %s recovery",
                 cases[i].label);
        snprintf(row, sizeof(row),
                 "demand %d commands, armed %d -> %d, repeat %d on ep %d, want %d on ep %d",
                 commands, posts, g_stub.n_timer_post, cmd, ep, cases[i].cmd, cases[i].ep);
        t_check(name, T_EXPECT_PASS,
                commands > 0 && g_stub.n_timer_post == posts + 1 &&
                cmd == cases[i].cmd && ep == cases[i].ep, row);
    }
}

/* Shared actuator (F02.2 B): the aggregate demand is an OR over the valid
 * channels, and the repeat has to carry the same command. */
static void shared_recovery_cases(void)
{
    static const struct {
        const char *label;
        int16_t  temp;
        uint16_t hum;
        int      cmd;           /* -1: no repeat may be armed */
    } cases[] = {
        { "temperature ON, humidity ON",   2000, 5000, ZCL_CMD_ONOFF_ON  },
        { "temperature ON, humidity OFF",  2000, 7000, ZCL_CMD_ONOFF_ON  },
        { "temperature OFF, humidity ON",  2600, 5000, ZCL_CMD_ONOFF_ON  },
        { "temperature OFF, humidity OFF", 2600, 7000, ZCL_CMD_ONOFF_OFF },
        { "temperature invalid, humidity ON",  SENSOR_TEMPERATURE_INVALID, 5000, ZCL_CMD_ONOFF_ON  },
        { "temperature invalid, humidity OFF", SENSOR_TEMPERATURE_INVALID, 7000, ZCL_CMD_ONOFF_OFF },
        { "humidity invalid, temperature ON",  2000, SENSOR_HUMIDITY_INVALID, ZCL_CMD_ONOFF_ON  },
        { "humidity invalid, temperature OFF", 2600, SENSOR_HUMIDITY_INVALID, ZCL_CMD_ONOFF_OFF },
        { "both invalid", SENSOR_TEMPERATURE_INVALID, SENSOR_HUMIDITY_INVALID, -1 },
    };
    char name[112];
    char row[176];

    for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        onoff_reset();
        onoff_bind(APP_ENDPOINT1);
        onoff_bind(APP_ENDPOINT2);
        g_stub.one_device = 1;
        config.temperature_onoff = 1;
        config.humidity_onoff = 1;
        config.repeat_cmd = 1;
        g_zcl_temperatureAttrs.temperature_onoff_high = 2500;
        g_zcl_temperatureAttrs.temperature_onoff_low = 1800;
        g_zcl_humidityAttrs.humidity_onoff_high = 6000;
        g_zcl_humidityAttrs.humidity_onoff_low = 4000;
        g_zcl_onOffSwitchCfgAttrs[0].switchActions = ZCL_SWITCH_ACTION_ON_OFF;
        g_zcl_onOffSwitchCfgAttrs[1].switchActions = ZCL_SWITCH_ACTION_ON_OFF;

        /* Both channels demand ON, then the shared actuator loses both sensors. */
        g_zcl_temperatureAttrs.value = 2000;
        g_zcl_humidityAttrs.value = 5000;
        proc_temp_hum_onoff();
        g_zcl_temperatureAttrs.value = SENSOR_TEMPERATURE_INVALID;
        g_zcl_humidityAttrs.value = SENSOR_HUMIDITY_INVALID;
        proc_temp_hum_onoff();
        int posts = g_stub.n_timer_post;
        int commands = g_stub.n_onoff_cmd;

        g_zcl_temperatureAttrs.value = cases[i].temp;
        g_zcl_humidityAttrs.value = cases[i].hum;
        proc_temp_hum_onoff();
        repeat_result_t r = run_repeat();

        snprintf(name, sizeof(name), "sensor/onoff: shared actuator, %s", cases[i].label);
        snprintf(row, sizeof(row),
                 "armed %d -> %d, repeat %d on ep %d (%d commands), want %d, commands %d -> %d",
                 posts, g_stub.n_timer_post, r.cmd, r.ep, r.commands, cases[i].cmd,
                 commands, g_stub.n_onoff_cmd);
        t_check(name, T_EXPECT_PASS, cases[i].cmd < 0
                ? (r.armed == 0 && r.commands == 0)
                : (r.armed == 1 && r.commands == 1 && r.cmd == cases[i].cmd), row);
    }
}

/* The nine demand states of the shared actuator: the attribute values plus the
 * command the repeat has to carry. -1 means "no measurement-driven command". */
typedef struct {
    const char *label;
    int16_t  temp;
    uint16_t hum;
    int      expect;
} demand_state_t;

/* The values sit outside the hysteresis band, so each state forces its demand
 * from any previous state and the expected command is path independent. */
static const demand_state_t demand_states[] = {
    { "temperature ON, humidity ON",       1700, 3900, ZCL_CMD_ONOFF_ON  },
    { "temperature ON, humidity OFF",      1700, 6200, ZCL_CMD_ONOFF_ON  },
    { "temperature ON, humidity invalid",  1700, SENSOR_HUMIDITY_INVALID, ZCL_CMD_ONOFF_ON },
    { "temperature OFF, humidity ON",      2600, 3900, ZCL_CMD_ONOFF_ON  },
    { "temperature OFF, humidity OFF",     2600, 6200, ZCL_CMD_ONOFF_OFF },
    { "temperature OFF, humidity invalid", 2600, SENSOR_HUMIDITY_INVALID, ZCL_CMD_ONOFF_OFF },
    { "temperature invalid, humidity ON",  SENSOR_TEMPERATURE_INVALID, 3900, ZCL_CMD_ONOFF_ON },
    { "temperature invalid, humidity OFF", SENSOR_TEMPERATURE_INVALID, 6200, ZCL_CMD_ONOFF_OFF },
    { "temperature invalid, humidity invalid",
      SENSOR_TEMPERATURE_INVALID, SENSOR_HUMIDITY_INVALID, -1 },
};

/* Every transition between those states. The source state leaves a repeat timer
 * running, as the periodic SDK timer does, so the target state has to reconcile
 * it with the new aggregate demand. */
static void shared_demand_transition_cases(void)
{
    const unsigned n = sizeof(demand_states) / sizeof(demand_states[0]);
    char name[144];
    char row[176];

    for (unsigned s = 0; s < n; s++) {
        for (unsigned d = 0; d < n; d++) {
            onoff_reset();
            onoff_bind(APP_ENDPOINT1);
            onoff_bind(APP_ENDPOINT2);
            g_stub.one_device = 1;
            config.temperature_onoff = 1;
            config.humidity_onoff = 1;
            config.repeat_cmd = 1;
            g_zcl_temperatureAttrs.temperature_onoff_high = 2500;
            g_zcl_temperatureAttrs.temperature_onoff_low = 1800;
            g_zcl_humidityAttrs.humidity_onoff_high = 6000;
            g_zcl_humidityAttrs.humidity_onoff_low = 4000;
            g_zcl_onOffSwitchCfgAttrs[0].switchActions = ZCL_SWITCH_ACTION_ON_OFF;
            g_zcl_onOffSwitchCfgAttrs[1].switchActions = ZCL_SWITCH_ACTION_ON_OFF;

            g_zcl_temperatureAttrs.value = demand_states[s].temp;
            g_zcl_humidityAttrs.value = demand_states[s].hum;
            proc_temp_hum_onoff();
            run_repeat();

            g_zcl_temperatureAttrs.value = demand_states[d].temp;
            g_zcl_humidityAttrs.value = demand_states[d].hum;
            proc_temp_hum_onoff();
            repeat_result_t r = run_repeat();

            snprintf(name, sizeof(name), "sensor/onoff: shared demand %s -> %s",
                     demand_states[s].label, demand_states[d].label);
            snprintf(row, sizeof(row), "armed %d, commands %d, last %d on ep %d, want %d",
                     r.armed, r.commands, r.cmd, r.ep, demand_states[d].expect);
            t_check(name, T_EXPECT_PASS, demand_states[d].expect < 0
                    ? (r.armed == 0 && r.commands == 0)
                    : (r.armed == 1 && r.commands == 1 &&
                       r.cmd == demand_states[d].expect), row);
        }
    }
}

/* The reported chain: an ON demand, a single invalid channel, then the same
 * demand restored while the surviving channel keeps its timer armed. */
static void shared_repeat_chain_cases(void)
{
    static const struct {
        const char *label;
        int16_t  temp;
        uint16_t hum;
        int      expect;
    } steps[] = {
        { "temperature demands ON", 2000, 7000, ZCL_CMD_ONOFF_ON },
        { "temperature invalid", SENSOR_TEMPERATURE_INVALID, 7000, ZCL_CMD_ONOFF_OFF },
        { "temperature restored", 2000, 7000, ZCL_CMD_ONOFF_ON },
    };
    char name[128];
    char row[160];

    onoff_reset();
    onoff_bind(APP_ENDPOINT1);
    onoff_bind(APP_ENDPOINT2);
    g_stub.one_device = 1;
    config.temperature_onoff = 1;
    config.humidity_onoff = 1;
    config.repeat_cmd = 1;
    g_zcl_temperatureAttrs.temperature_onoff_high = 2500;
    g_zcl_temperatureAttrs.temperature_onoff_low = 1800;
    g_zcl_humidityAttrs.humidity_onoff_high = 6000;
    g_zcl_humidityAttrs.humidity_onoff_low = 4000;
    g_zcl_onOffSwitchCfgAttrs[0].switchActions = ZCL_SWITCH_ACTION_ON_OFF;
    g_zcl_onOffSwitchCfgAttrs[1].switchActions = ZCL_SWITCH_ACTION_ON_OFF;

    for (unsigned i = 0; i < sizeof(steps) / sizeof(steps[0]); i++) {
        g_zcl_temperatureAttrs.value = steps[i].temp;
        g_zcl_humidityAttrs.value = steps[i].hum;
        proc_temp_hum_onoff();
        repeat_result_t r = run_repeat();

        snprintf(name, sizeof(name), "sensor/onoff: shared chain, %s", steps[i].label);
        snprintf(row, sizeof(row), "armed %d, commands %d, last %d on ep %d, want %d",
                 r.armed, r.commands, r.cmd, r.ep, steps[i].expect);
        t_check(name, T_EXPECT_PASS, r.armed == 1 && r.commands == 1 &&
                r.cmd == steps[i].expect, row);
    }
}

/********************************************************************** */
/* Layer 4: CHT8305 supply gate (F03)                                    */
/********************************************************************** */

/* Datasheet: SENSYLINK CHT8305, Oct. 2017 Rev. 1.1, recommended operating
 * conditions, supply voltage 2.5 .. 5.0 V. The gate is experimental: it is
 * evaluated on drv_get_adc_data(), the board's battery measurement, and neither
 * the sensor supply topology nor the ADC error is characterised here. */

/* A fresh application state at a given supply level, in mV. */
static void supply_reset(int mv)
{
    app_reset();
    g_stub.adc_mv = mv;
}

/* What zcl_setAttrVal() does on the target: the attribute ends up holding the
 * published value. The stub records the value without an attribute table. */
static void publish_to_attributes(void)
{
    g_zcl_temperatureAttrs.value = (int16_t)g_stub.temp_published;
    g_zcl_humidityAttrs.value = g_stub.hum_published;
}

static void supply_cases(void)
{
    char name[128];
    char detail[192];

    /* Startup below the trip point, through the call src/app_main.c makes:
     * app_sensor_init() has to evaluate the gate before it touches the bus, so
     * the sensor is not scanned, addressed or configured at all. */
    supply_reset(SENSOR_UNDERVOLTAGE_MV - 200);
    sensor_error_t init_status = app_sensor_init();
    int scans_after_init = g_stub.n_scan;
    for (int i = 0; i < 3; i++) {
        app_sensor_measurement();
    }
    snprintf(detail, sizeof(detail),
             "init %d, scans %d, reads %d, attribute writes %d, valid %d",
             init_status, g_stub.n_scan, g_stub.n_i2c_read, g_stub.n_setattr,
             app_sensor_measurement_valid());
    t_check("sensor/supply: startup below the trip point initialises nothing and publishes nothing",
            T_EXPECT_PASS, init_status != SENSOR_OK && scans_after_init == 0 &&
            g_stub.n_scan == 0 && g_stub.n_i2c_read == 0 && g_stub.n_setattr == 0 &&
            !app_sensor_measurement_valid(), detail);

    /* The same call at a healthy supply still initialises, so the gate does not
     * disable the sensor: only the level decides. */
    supply_reset(3000);
    sensor_error_t init_ok = app_sensor_init();
    int scans_ok = g_stub.n_scan;
    app_sensor_measurement();
    snprintf(detail, sizeof(detail), "init %d, scans %d, valid %d, temperature %d",
             init_ok, scans_ok, app_sensor_measurement_valid(), g_stub.temp_published);
    t_check("sensor/supply: startup at a healthy supply initialises and measures",
            T_EXPECT_PASS, init_ok == SENSOR_OK && scans_ok > 0 &&
            app_sensor_measurement_valid() && g_stub.temp_count == 1 &&
            g_stub.temp_published == VALID_TEMP, detail);

    /* A startup that was refused must not become valid by itself: the sensor
     * stays untouchable until the supply reaches the recovery level, and only a
     * successful acquisition after that publishes. */
    supply_reset(SENSOR_UNDERVOLTAGE_MV - 50);
    sensor_error_t init_gated = app_sensor_init();
    int scans_gated = g_stub.n_scan;
    g_stub.adc_mv = SENSOR_RECOVERY_MV - 1;
    app_sensor_measurement();
    snprintf(detail, sizeof(detail),
             "init %d at %d mV, scans %d, then %d mV: valid %d, writes %d",
             init_gated, SENSOR_UNDERVOLTAGE_MV - 50, scans_gated,
             SENSOR_RECOVERY_MV - 1, app_sensor_measurement_valid(), g_stub.temp_count);
    t_check("sensor/supply: a refused startup stays gated below the recovery level",
            T_EXPECT_PASS, init_gated != SENSOR_OK && scans_gated == 0 &&
            !app_sensor_measurement_valid() && g_stub.temp_count == 0, detail);

    g_stub.adc_mv = SENSOR_RECOVERY_MV;
    app_sensor_measurement();
    snprintf(detail, sizeof(detail), "after recovery: valid %d, temperature %d, writes %d",
             app_sensor_measurement_valid(), g_stub.temp_published, g_stub.temp_count);
    t_check("sensor/supply: recovery above the recovery level initialises the sensor once",
            T_EXPECT_PASS, app_sensor_measurement_valid() && g_stub.n_scan > scans_gated &&
            g_stub.temp_count == 1 && g_stub.temp_published == VALID_TEMP, detail);

    /* Immediately below, at and above the trip point, each row starting from a
     * valid measurement at a healthy supply. The gate opens only above
     * SENSOR_UNDERVOLTAGE_MV, so the trip value itself is accepted. */
    {
        static const struct {
            const char *label;
            int mv;
            int valid;
        } rows[] = {
            { "one mV below the trip point invalidates a valid measurement",
              SENSOR_UNDERVOLTAGE_MV - 1, 0 },
            { "the trip point itself keeps the measurement valid",
              SENSOR_UNDERVOLTAGE_MV,     1 },
            { "one mV above the trip point keeps the measurement valid",
              SENSOR_UNDERVOLTAGE_MV + 1, 1 },
        };

        for (unsigned i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
            supply_reset(3300);
            app_sensor_init();
            app_sensor_measurement();
            g_stub.adc_mv = rows[i].mv;
            app_sensor_measurement();

            snprintf(name, sizeof(name), "sensor/supply: %s", rows[i].label);
            snprintf(detail, sizeof(detail),
                     "%d mV: valid %d, writes %d, temperature 0x%04x, humidity 0x%04x",
                     rows[i].mv, app_sensor_measurement_valid(), g_stub.temp_count,
                     (u16)g_stub.temp_published, g_stub.hum_published);
            t_check(name, T_EXPECT_PASS,
                    app_sensor_measurement_valid() == rows[i].valid &&
                    g_stub.temp_count == 2 && g_stub.hum_count == 2 &&
                    (rows[i].valid
                     ? (g_stub.temp_published == VALID_TEMP &&
                        g_stub.hum_published == VALID_HUM)
                     : (g_stub.temp_published == SENSOR_TEMPERATURE_INVALID &&
                        g_stub.hum_published == SENSOR_HUMIDITY_INVALID)), detail);
        }
    }

    /* A drop after a valid acquisition invalidates at once: SENSOR_FAILURE_LIMIT
     * counts bus errors, not physics, and the sensor is not touched again. */
    supply_reset(3000);
    app_sensor_init();
    app_sensor_measurement();
    int reads_before = g_stub.n_i2c_read;
    g_stub.adc_mv = SENSOR_UNDERVOLTAGE_MV - 1;
    app_sensor_measurement();
    snprintf(detail, sizeof(detail),
             "valid %d, temperature 0x%04x, humidity 0x%04x, I2C reads %d -> %d",
             app_sensor_measurement_valid(), (u16)g_stub.temp_published,
             g_stub.hum_published, reads_before, g_stub.n_i2c_read);
    t_check("sensor/supply: a drop after a valid acquisition invalidates immediately",
            T_EXPECT_PASS, !app_sensor_measurement_valid() && g_stub.temp_count == 2 &&
            g_stub.temp_published == SENSOR_TEMPERATURE_INVALID &&
            g_stub.hum_published == SENSOR_HUMIDITY_INVALID &&
            g_stub.n_i2c_read == reads_before, detail);

    /* Persistent undervoltage: one ADC sample per acquisition, no I2C traffic,
     * no repeated initialisation, no further publication. */
    {
        int scans = g_stub.n_scan;
        int reads = g_stub.n_i2c_read;
        int writes = g_stub.temp_count;
        int adc = g_stub.n_adc;

        for (int i = 0; i < 10; i++) {
            app_sensor_measurement();
        }
        snprintf(detail, sizeof(detail),
                 "10 acquisitions: ADC %d -> %d, scans +%d, I2C reads +%d, writes +%d",
                 adc, g_stub.n_adc, g_stub.n_scan - scans, g_stub.n_i2c_read - reads,
                 g_stub.temp_count - writes);
        t_check("sensor/supply: persistent undervoltage costs one ADC sample per acquisition",
                T_EXPECT_PASS, g_stub.n_adc == adc + 10 && g_stub.n_scan == scans &&
                g_stub.n_i2c_read == reads && g_stub.temp_count == writes, detail);
    }

    /* Same with no device at all: initialisation must not be attempted while
     * the gate is closed, not even once. */
    supply_reset(SENSOR_UNDERVOLTAGE_MV - 200);
    g_stub.present = 0;
    for (int i = 0; i < 5; i++) {
        app_sensor_measurement();
    }
    snprintf(detail, sizeof(detail),
             "5 acquisitions: %d scans, %d reads, %d attribute writes, valid %d",
             g_stub.n_scan, g_stub.n_i2c_read, g_stub.n_setattr,
             app_sensor_measurement_valid());
    t_check("sensor/supply: no initialisation is attempted while the gate is closed",
            T_EXPECT_PASS, g_stub.n_scan == 0 && g_stub.n_i2c_read == 0 &&
            g_stub.n_setattr == 0 && !app_sensor_measurement_valid(), detail);

    /* Oscillation around the trip point: the latch holds, so the measurement
     * stays invalid until SENSOR_RECOVERY_MV and only one invalidation happens. */
    supply_reset(3000);
    app_sensor_init();
    app_sensor_measurement();
    {
        static const int oscillation[] = { 2550, 2650, 2599, 2699, 2400, 2650 };
        int refused = 0;

        for (unsigned i = 0; i < sizeof(oscillation) / sizeof(oscillation[0]); i++) {
            g_stub.adc_mv = oscillation[i];
            app_sensor_measurement();
            if (!app_sensor_measurement_valid()) refused++;
        }
        snprintf(detail, sizeof(detail),
                 "%u samples between 2400 and 2699 mV: %d refused, writes %d, valid %d",
                 (unsigned)(sizeof(oscillation) / sizeof(oscillation[0])), refused,
                 g_stub.temp_count, app_sensor_measurement_valid());
        t_check("sensor/supply: oscillation around the trip point stays latched",
                T_EXPECT_PASS, refused == 6 && g_stub.temp_count == 2 &&
                !app_sensor_measurement_valid(), detail);
    }

    /* Recovery boundary, continuing from the latched state above. */
    reads_before = g_stub.n_i2c_read;
    g_stub.adc_mv = SENSOR_RECOVERY_MV - 1;
    app_sensor_measurement();
    snprintf(detail, sizeof(detail), "%d mV: valid %d, I2C reads %d -> %d",
             SENSOR_RECOVERY_MV - 1, app_sensor_measurement_valid(), reads_before,
             g_stub.n_i2c_read);
    t_check("sensor/supply: one mV below the recovery level stays invalid",
            T_EXPECT_PASS, !app_sensor_measurement_valid() &&
            g_stub.n_i2c_read == reads_before, detail);

    reads_before = g_stub.n_i2c_read;
    g_stub.adc_mv = SENSOR_RECOVERY_MV;
    app_sensor_measurement();
    snprintf(detail, sizeof(detail), "%d mV: valid %d, reads +%d, temperature %d",
             SENSOR_RECOVERY_MV, app_sensor_measurement_valid(),
             g_stub.n_i2c_read - reads_before, g_stub.temp_published);
    t_check("sensor/supply: recovery reinitialises once and republishes a valid value",
            T_EXPECT_PASS, app_sensor_measurement_valid() &&
            g_stub.n_i2c_read > reads_before && g_stub.temp_count == 3 &&
            g_stub.temp_published == VALID_TEMP && g_stub.hum_published == VALID_HUM,
            detail);

    /* Voltage recovery alone is not enough: a failed acquisition keeps the
     * measurement invalid, and a later success restores it. */
    supply_reset(3000);
    app_sensor_init();
    app_sensor_measurement();
    g_stub.adc_mv = 2400;
    app_sensor_measurement();
    g_stub.adc_mv = 2800;
    g_stub.read_fail_budget = 1000;
    int writes_before = g_stub.temp_count;
    for (int i = 0; i < 5; i++) {
        app_sensor_measurement();
    }
    snprintf(detail, sizeof(detail), "5 failed acquisitions after recovery: valid %d, writes +%d",
             app_sensor_measurement_valid(), g_stub.temp_count - writes_before);
    t_check("sensor/supply: a failed acquisition after recovery keeps the measurement invalid",
            T_EXPECT_PASS, !app_sensor_measurement_valid() &&
            g_stub.temp_count == writes_before, detail);

    g_stub.read_fail_budget = 0;
    app_sensor_measurement();
    snprintf(detail, sizeof(detail), "after the bus answers: valid %d, writes +%d, temperature %d",
             app_sensor_measurement_valid(), g_stub.temp_count - writes_before,
             g_stub.temp_published);
    t_check("sensor/supply: a successful acquisition after recovery restores validity",
            T_EXPECT_PASS, app_sensor_measurement_valid() &&
            g_stub.temp_count == writes_before + 1 &&
            g_stub.temp_published == VALID_TEMP, detail);

    /* Retained raw values must not be republished through an offset write while
     * the supply is low. */
    supply_reset(3000);
    app_sensor_init();
    app_sensor_measurement();
    g_stub.adc_mv = SENSOR_UNDERVOLTAGE_MV - 1;
    app_sensor_measurement();
    writes_before = g_stub.temp_count;
    config.temperature_offset = 100;
    app_sensor_set_temperature();
    config.humidity_offset = 100;
    app_sensor_set_humidity();
    app_sensor_measurement();
    app_sensor_set_temperature();
    snprintf(detail, sizeof(detail),
             "offset +1.00 C: writes %d -> %d, temperature 0x%04x",
             writes_before, g_stub.temp_count, (u16)g_stub.temp_published);
    t_check("sensor/supply: an offset change cannot republish values retained below the trip point",
            T_EXPECT_PASS, g_stub.temp_count == writes_before &&
            g_stub.hum_count == writes_before &&
            g_stub.temp_published == SENSOR_TEMPERATURE_INVALID, detail);

    /* The invalid measurement reaches the ZCL attributes, so the autonomous
     * control has to hold its state and drop the repeat command. */
    {
        onoff_reset();
        onoff_bind(APP_ENDPOINT1);
        g_stub.one_device = 1;
        config.temperature_onoff = 1;
        config.repeat_cmd = 1;
        g_zcl_temperatureAttrs.temperature_onoff_high = 2500;
        g_zcl_onOffSwitchCfgAttrs[0].switchActions = ZCL_SWITCH_ACTION_ON_OFF;

        g_stub.adc_mv = 3000;
        app_sensor_init();
        app_sensor_measurement();
        publish_to_attributes();
        proc_temp_hum_onoff();
        int commands = g_stub.n_onoff_cmd;
        int posts = g_stub.n_timer_post;
        int cancels = g_stub.n_timer_cancel;

        g_stub.adc_mv = 2400;
        app_sensor_measurement();
        publish_to_attributes();
        proc_temp_hum_onoff();
        repeat_result_t r = run_repeat();

        snprintf(detail, sizeof(detail),
                 "armed %d, commands %d, cancelled %d -> %d, attributes 0x%04x/0x%04x",
                 posts, g_stub.n_onoff_cmd, cancels, g_stub.n_timer_cancel,
                 (u16)g_zcl_temperatureAttrs.value, g_zcl_humidityAttrs.value);
        t_check("sensor/supply: undervoltage stops the control command and its repeat",
                T_EXPECT_PASS, posts == 1 && commands == 1 &&
                g_zcl_temperatureAttrs.value == SENSOR_TEMPERATURE_INVALID &&
                g_zcl_humidityAttrs.value == SENSOR_HUMIDITY_INVALID &&
                g_stub.n_onoff_cmd == commands && g_stub.n_timer_cancel == cancels + 1 &&
                r.armed == 0 && r.commands == 0, detail);
    }

    /* Control: the I2C failure path is unchanged at a healthy supply, so the
     * gate did not take over the recovery mechanism. */
    supply_reset(3000);
    app_sensor_init();
    app_sensor_measurement();
    invalidate();
    int writes_after_limit = g_stub.temp_count;
    app_sensor_measurement();
    snprintf(detail, sizeof(detail),
             "three I2C failures then a success: valid %d, writes %d -> %d",
             app_sensor_measurement_valid(), writes_after_limit, g_stub.temp_count);
    t_check("sensor/supply: I2C failure and recovery are unchanged at a healthy supply",
            T_EXPECT_PASS, writes_after_limit == 2 &&
            app_sensor_measurement_valid() && g_stub.temp_count == 3 &&
            g_stub.temp_published == VALID_TEMP, detail);

    /* Not decidable on the host. The gate is experimental until these are
     * measured: it assumes the sensor is powered from the node drv_get_adc_data()
     * monitors and that this ADC is accurate enough to place a 2.5 V limit. */
    t_blocked("sensor/supply: CHT8305 VCC versus the node the ADC measures",
              "supply topology is not documented; VOLTAGE_DETECT_PIN only names "
              "a GPIO, and the 8258 VBAT path cannot be verified without hardware");
    t_blocked("sensor/supply: ADC accuracy on the supply node",
              "the reference is factory-trimmed and the error of the VBAT path is "
              "unspecified; needs a calibrated supply sweep");
    t_blocked("sensor/supply: cost of the extra ADC sample",
              "about 0.7 ms and one SAR conversion per acquisition; needs a current "
              "measurement to state the consumption");
    t_blocked("sensor/supply: behaviour at a real 2.2 .. 2.5 V supply",
              "needs bench validation of the sensor output and of the MCU protection "
              "at BATTERY_SAFETY_THRESHOLD");
    t_blocked("sensor/supply: operation across the NiMH discharge cycle",
              "the normal power source is two NiMH cells, nominal 2400 mV, which is "
              "mostly below the recovery level; needs the sweep in docs/VALIDATION.md");
}

int main(void)
{
    driver_cases();
    app_cases();
    onoff_cases();
    separate_recovery_cases();
    shared_recovery_cases();
    shared_demand_transition_cases();
    shared_repeat_chain_cases();
    supply_cases();

    return t_finish("sensor");
}
