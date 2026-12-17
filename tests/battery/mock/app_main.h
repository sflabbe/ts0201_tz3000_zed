/*
 * app_main.h - stub of the application layer used by src/app_battery.c.
 *
 * BATTERY_SAFETY_THRESHOLD and TIMEOUT_2HOUR are the values the production
 * headers pull in from the SDK and app_utility.h (see the comments); the
 * battery limits themselves come from the production src/include/app_battery.h.
 */
#ifndef TESTS_BATTERY_MOCK_APP_MAIN_H
#define TESTS_BATTERY_MOCK_APP_MAIN_H

#include "tl_common.h"
#include "zcl_include.h"

#define BATTERY_SAFETY_THRESHOLD            2200        /* tl_zigbee_sdk/proj/drivers/drv_hw.h:27 */
#define TIMEOUT_2HOUR                       (7200 * 1000) /* src/include/app_utility.h:44 */

#define APP_ENDPOINT1                       1
#define ZCL_CLUSTER_GEN_POWER_CFG           0x0001
#define ZCL_ATTRID_BATTERY_VOLTAGE          0x0020
#define ZCL_ATTRID_BATTERY_PERCENTAGE_REMAINING 0x0021

#define APP_DEBUG(compile_flag, ...)        do { (void)(compile_flag); } while (0)
#define DEBUG_BATTERY_EN                    0

#include "app_battery.h"    /* production: MIN_VBAT_MV, MAX_VBAT_MV, prototypes */

/* SDK and ZCL services replaced by the test. */
uint16_t drv_get_adc_data(void);
status_t zcl_setAttrVal(u8 endpoint, u16 clusterId, u16 attrId, u8 *val);

#endif /* TESTS_BATTERY_MOCK_APP_MAIN_H */
