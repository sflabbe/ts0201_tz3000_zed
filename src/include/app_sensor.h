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

sensor_error_t app_sensor_init();
void    app_sensor_measurement();
bool    app_sensor_measurement_valid();
void    app_sensor_set_temperature();
void    app_sensor_set_humidity();
uint16_t app_sensor_get_period();

#endif /* SRC_INCLUDE_APP_SENSOR_H_ */
