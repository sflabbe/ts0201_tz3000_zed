/*
 * sensor_test.c - CHT8305 and measurement-failure tests.
 *
 * Two layers, one binary:
 *   1. src/sensors/cht8305.c compiled unmodified, driven through its own
 *      read/write/delay callbacks, which the test implements.
 *   2. src/app_sensor.c compiled unmodified, linked with the same driver and
 *      the I2C stub in tests/mock/stub.c (a single CHT8305 at 0x40).
 *
 * Case order matters: `dev` in cht8305.c is a file static, so the "read before
 * init" case must run before any successful initialisation.
 *
 * Not simulated: the supply voltage, the I2C bus itself (clock stretching,
 * stuck lines, timing) and the ZCL/APS path that consumes the measurements.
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
    char detail[128];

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

    /* Known defect: the driver keeps the last good raw values on failure, so a
     * caller that ignores the status reads back an obsolete measurement. */
    device_reset();
    device_attach(&dev);
    cht8305_init(&dev);
    dev_model.raw_temp = 0x2345;
    dev_model.raw_hum = 0x3456;
    cht8305_readSensor();
    dev_model.read_fail_budget = 100;
    int failure = cht8305_readSensor();
    snprintf(detail, sizeof(detail),
             "after a failed acquisition: status %d, raw 0x%04x/0x%04x",
             failure, dev.raw_temp, dev.raw_hum);
    t_check("sensor/cht8305: a failed acquisition does not keep the old raw values",
            T_EXPECT_XFAIL, dev.raw_temp != 0x2345 || dev.raw_hum != 0x3456, detail);
}

/********************************************************************** */
/* Layer 2: src/app_sensor.c on top of the I2C model                     */
/********************************************************************** */

static void app_reset(void)
{
    stub_reset();
    memset(&reportingTab, 0, sizeof(reportingTab));
    config.read_sensors_period = DEFAULT_READ_SENSORS_PERIOD;
}

static void app_cases(void)
{
    char detail[128];

    /* Successful acquisition: 0x8000 -> 42.50 C, 0x8000 -> 50.00 %, which is
     * what 16500 * 0x8000 / 65535 - 4000 and 10000 * 0x8000 / 65535 give. */
    app_reset();
    sensor_error_t init_status = app_sensor_init();
    app_sensor_measurement();
    snprintf(detail, sizeof(detail), "init %d, temperature %d, humidity %u",
             init_status, g_stub.temp_published, g_stub.hum_published);
    t_check("sensor/app: a successful acquisition publishes temperature and humidity",
            T_EXPECT_PASS, init_status == SENSOR_OK && g_stub.temp_count == 1 &&
            g_stub.hum_count == 1 && g_stub.temp_published == 4250 &&
            g_stub.hum_published == 5000, detail);

    /* Transient failure: the acquisition is lost, the next one publishes. */
    app_reset();
    app_sensor_init();
    g_stub.read_fail_budget = 3;            /* all three driver attempts fail */
    app_sensor_measurement();
    int published_during_failure = g_stub.temp_count + g_stub.hum_count;
    g_stub.raw_temp = 0x4000;               /* 1.25 C */
    app_sensor_measurement();
    snprintf(detail, sizeof(detail),
             "during failure %d writes, after recovery %d with %d",
             published_during_failure, g_stub.temp_count, g_stub.temp_published);
    t_check("sensor/app: a failed acquisition publishes nothing", T_EXPECT_PASS,
            published_during_failure == 0, detail);
    t_check("sensor/app: acquisition recovers after a transient failure",
            T_EXPECT_PASS, g_stub.temp_count == 1 && g_stub.temp_published == 125,
            detail);

    /* Persistent failure: the previous measurement stays published. */
    app_reset();
    app_sensor_init();
    app_sensor_measurement();
    int16_t good_temp = g_stub.temp_published;
    g_stub.read_fail_budget = 1000;
    for (int i = 0; i < 20; i++) {
        app_sensor_measurement();
    }
    snprintf(detail, sizeof(detail),
             "20 failed acquisitions, still published %d (last good value), writes %d",
             g_stub.temp_published, g_stub.temp_count);
    t_check("sensor/app: an obsolete measurement is not retained indefinitely",
            T_EXPECT_XFAIL, g_stub.temp_published != good_temp || g_stub.temp_count > 1,
            detail);

    /* No reinitialisation while the failure persists. */
    app_reset();
    app_sensor_init();
    int scans_after_init = g_stub.n_scan;
    g_stub.read_fail_budget = 1000;
    for (int i = 0; i < 20; i++) {
        app_sensor_measurement();
    }
    snprintf(detail, sizeof(detail), "address scans: %d after init, %d total",
             scans_after_init, g_stub.n_scan);
    t_check("sensor/app: persistent read failures reinitialise the sensor",
            T_EXPECT_XFAIL, g_stub.n_scan > scans_after_init, detail);

    /* Recovery after a persistent failure. */
    app_reset();
    app_sensor_init();
    g_stub.read_fail_budget = 1000;
    for (int i = 0; i < 5; i++) {
        app_sensor_measurement();
    }
    g_stub.read_fail_budget = 0;
    g_stub.raw_temp = 0x6000;               /* 21.87 C */
    g_stub.raw_hum = 0x6000;
    app_sensor_measurement();
    snprintf(detail, sizeof(detail), "temperature %d, humidity %u",
             g_stub.temp_published, g_stub.hum_published);
    t_check("sensor/app: acquisition recovers after a persistent failure",
            T_EXPECT_PASS, g_stub.temp_count == 1 && g_stub.temp_published == 2187,
            detail);

    /* Failed start-up: nothing is published, and set_* stay silent. */
    app_reset();
    g_stub.present = 0;
    sensor_error_t failed_init = app_sensor_init();
    app_sensor_set_temperature();
    app_sensor_set_humidity();
    snprintf(detail, sizeof(detail), "init status %d, attribute writes %d",
             failed_init, g_stub.n_setattr);
    t_check("sensor/app: no measurement is published before a successful init",
            T_EXPECT_PASS, failed_init != SENSOR_OK && g_stub.n_setattr == 0, detail);

    /* The same call retries the init until the device answers. */
    int scans_before = g_stub.n_scan;
    app_sensor_measurement();
    int scans_retry = g_stub.n_scan;
    g_stub.present = 1;
    g_stub.raw_temp = 0x8000;
    g_stub.raw_hum = 0x8000;
    app_sensor_measurement();
    snprintf(detail, sizeof(detail),
             "scans %d -> %d, published %d with temperature %d",
             scans_before, scans_retry, g_stub.temp_count, g_stub.temp_published);
    t_check("sensor/app: a failed init is retried on the next measurement",
            T_EXPECT_PASS, scans_retry > scans_before && g_stub.temp_count == 1 &&
            g_stub.temp_published == 4250, detail);

    /* Documented, not testable here: everything below needs the stack. */
    t_blocked("sensor/app: invalid or start-up measurements reaching the autonomous "
              "On/Off logic",
              "app_on_off.c reads the ZCL attributes and sends commands through "
              "APS; needs stack mocks or a Zigbee2MQTT integration test");
    t_blocked("sensor/app: CHT8305 supply below its 2.5 V minimum",
              "no voltage gate exists in the acquisition path; needs bench "
              "validation of the sensor, not a host test");
}

int main(void)
{
    driver_cases();
    app_cases();

    return t_finish("sensor");
}
