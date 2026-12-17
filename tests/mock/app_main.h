/*
 * app_main.h - stub of the application layer for the F01 host tests.
 *
 * src/app_sensor.c and src/sensors/cht8305.c are compiled unmodified against
 * this header. Everything below is either taken from the production headers
 * (see the comment on each item) or is a declaration whose implementation is
 * the stub in mock/stubs.c or the test that links it.
 */
#ifndef TESTS_MOCK_APP_MAIN_H
#define TESTS_MOCK_APP_MAIN_H

#include "tl_common.h"
#include "zcl_include.h"

/* src/include/app_cfg.h: sensor type ids, and the board that is under test
 * (src/common/board_hxdz_zbwsd_v02.h:14). */
#define SENSOR_CHT8305              0
#define SENSOR_SHT30                1
#define SENSOR_SHT40                2
#define SENSOR_AHT20                3
#ifndef SENSOR_USED
#define SENSOR_USED                 SENSOR_CHT8305
#endif

#define I2C_DRV_HARD                1
#define I2C_DRV_SOFT                0
#define I2C_DRV_USED                I2C_DRV_HARD

/* The release build has no UART output (DEBUG="-DUART_PRINTF_MODE=OFF"). */
#define UART_PRINTF_MODE            0
#define USB_PRINTF_MODE             0
#define DEBUG_SENSOR_EN             0
#define DEBUG_BATTERY_EN            0
#define DEBUG_ONOFF_EN              0   /* src/include/app_cfg.h:85, logs are off */
#define ONOFFCFG_AMT                2   /* src/include/app_cfg.h:58 */

typedef u8 nv_sts_t;    /* tl_zigbee_sdk/proj/drivers/drv_nv.h:375 (enum there) */

#include "app_config.h"     /* production: config_t, config, READ_SENSORS_PERIOD_MAX */
#include "app_sensor.h"     /* production: sensor_error_t, public prototypes */
#include "cht8305.h"        /* production: cht8305_dev_t, register map */
#include "app_binding.h"    /* production: onoff_get_one_device(), app_edle_bind_tbl() */
#include "app_on_off.h"     /* production: proc_temp_hum_onoff(), reset_control_*() */

/* Attribute payloads of the two measurement clusters, copied field for field
 * from src/include/app_endpoint_cfg.h:61-91. Only the members src/app_on_off.c
 * reads are used by the tests. */
typedef struct {
    int16_t  value;
    int16_t  minValue;
    int16_t  maxValue;
    uint16_t read_sensors_period;
    int16_t  temperature_offset;
    uint8_t  temperature_onoff;
    int16_t  temperature_onoff_low;
    int16_t  temperature_onoff_high;
    uint8_t  repeat_cmd;
} zcl_temperatureAttr_t;

typedef struct {
    uint16_t value;
    uint16_t minValue;
    uint16_t maxValue;
    int16_t  humidity_offset;
    uint8_t  humidity_onoff;
    uint16_t humidity_onoff_low;
    uint16_t humidity_onoff_high;
} zcl_humidityAttr_t;

typedef struct {
    uint8_t switchType;
    uint8_t switchActions;
} zcl_onOffSwitchCfgAttr_t;

extern zcl_temperatureAttr_t     g_zcl_temperatureAttrs;
extern zcl_humidityAttr_t        g_zcl_humidityAttrs;
extern zcl_onOffSwitchCfgAttr_t  g_zcl_onOffSwitchCfgAttrs[2];

#define zcl_temperatureAttrGet()    (&g_zcl_temperatureAttrs)
#define zcl_humidityAttrGet()       (&g_zcl_humidityAttrs)
#define zcl_onOffSwitchCfgAttrGet() (g_zcl_onOffSwitchCfgAttrs)

enum {
    APP_ENDPOINT1 = 0x01,       /* src/include/app_endpoint_cfg.h:4-7 */
    APP_ENDPOINT2
};
#define TIMEOUT_3SEC                (3 * 1000)  /* src/include/app_utility.h:22 */

/* Fields of app_ctx_t that src/app_sensor.c touches (src/include/app_main.h:37). */
typedef struct {
    ev_timer_event_t *timerSetPollRateEvt;
    uint32_t          read_sensor_time;
    uint16_t          read_sensor_period;
    uint32_t          read_sensor_period95p;
} app_ctx_t;

extern app_ctx_t g_appCtx;

/* SDK / application services replaced by the harness. */
void    app_setPollRate(uint32_t sec);                          /* app_utility.c */
void    app_i2c_init(void);                                     /* app_i2c.c    */
uint8_t scan_i2c_addr(uint8_t address);                         /* app_i2c.c    */
void    sleep_ms(uint32_t ms);                                  /* delay        */
void    drv_wd_clear(void);                                     /* watchdog     */
void    drv_i2c_read_series(u8 slaveID, u32 addr, u32 addrLen, u8 *dataBuf, int dataLen);
void    drv_i2c_write_series(u8 slaveID, u32 addr, u32 addrLen, u8 *dataBuf, int dataLen);
extern u8 reg_i2c_status;
#define FLD_I2C_NAK                 0x04        /* tl_zigbee_sdk/platform/chip_8258/register.h:50 */
status_t zcl_setAttrVal(u8 endpoint, u16 clusterId, u16 attrId, u8 *val);

/* tl_zigbee_sdk/proj/drivers/drv_adc.h:35; the supply model is in stub.c. */
u16     drv_get_adc_data(void);

#endif /* TESTS_MOCK_APP_MAIN_H */
