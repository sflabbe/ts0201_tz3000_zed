#ifndef SRC_INCLUDE_APP_SENSOR_H_
#define SRC_INCLUDE_APP_SENSOR_H_

#include "cht8305.h"
#include "sht30.h"
#include "sht40.h"
#include "aht20.h"

typedef enum {
    SENSOR_OK = 0,
    SENSOR_ERROR,
    SENSOR_ERR_NULL_PTR,
    SENSOR_ERR_INIT_FAIL,
    SENSOR_ERR_COMM_FAIL,
    SENSOR_ERR_MODE_FAIL,
    SENSOR_ERR_INVALID_LEN,
    SENSOR_ERR_DEV_NOT_FOUND,
    SENSOR_ERR_ADDR_NOT_FOUND,
    SENSOR_ERR_CRC,
    SENSOR_ERR_ID,
} sensor_error_t;

/* ZCL "invalid" values of the measured attributes: 0x8000 for the int16
 * temperature, 0xFFFF for the uint16 relative humidity. They are also the
 * power-on values in src/app_endpoint_cfg.c. */
#define SENSOR_TEMPERATURE_INVALID      ((int16_t)0x8000)
#define SENSOR_HUMIDITY_INVALID         ((uint16_t)0xFFFF)

/* Consecutive failed acquisitions after which the measurement is invalidated
 * and the sensor is reinitialised on the next acquisition. */
#define SENSOR_FAILURE_LIMIT            3

#if (SENSOR_USED == SENSOR_CHT8305)
/* Datasheet: SENSYLINK CHT8305, Oct. 2017 Rev. 1.1, recommended operating
 * conditions - supply voltage VCC 2.5 .. 5.0 V. Below 2.5 V no measurement is
 * specified, so none may be published.
 *
 * Experimental (F03). The gate is evaluated on drv_get_adc_data(), the board's
 * battery measurement, not on a dedicated sensor-supply measurement: the sensor
 * supply topology and the ADC error are not characterised (docs/ROADMAP.md).
 * The trip point keeps 100 mV (4 %) of margin on the safe side, because a
 * reading that is too high would accept a measurement taken below the minimum.
 */
#define SENSOR_SUPPLY_MIN_MV            2500
#define SENSOR_UNDERVOLTAGE_MV          (SENSOR_SUPPLY_MIN_MV + 100)
/* Validity returns only above this level and only after a successful
 * acquisition. 100 mV of hysteresis is far above the ADC step (about 1.2 mV)
 * and below any healthy battery, so an oscillating supply cannot re-enable the
 * sensor and a good battery cannot stay blocked. */
#define SENSOR_RECOVERY_MV              (SENSOR_UNDERVOLTAGE_MV + 100)
#endif

sensor_error_t app_sensor_init();
void    app_sensor_measurement();
bool    app_sensor_measurement_valid();
void    app_sensor_set_temperature();
void    app_sensor_set_humidity();
uint16_t app_sensor_get_period();

#endif /* SRC_INCLUDE_APP_SENSOR_H_ */
