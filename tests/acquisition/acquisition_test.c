/*
 * acquisition_test.c - regression tests for app_sensor_get_period()
 * (src/app_sensor.c:592-638).
 *
 * src/app_sensor.c and src/zigbee/zcl/zcl_reporting.c are compiled unmodified;
 * the reporting table is populated through the production
 * zcl_reportCfgInfoEntryUpdate(), so the input of app_sensor_get_period() is
 * what the device would really hold, and zcl_reportingEntryActiveNumGet() is
 * the production function.
 *
 * Only the two timers, the ZCL attribute writes and the SDK I2C calls are
 * stubbed (tests/mock/stub.c). The acquisition *logic* is not modified: F01
 * records the current behaviour and must not fix it.
 */
#include "stub.h"
#include "result.h"

#include <stdio.h>

#define TEMP_CLUSTER    ZCL_CLUSTER_MS_TEMPERATURE_MEASUREMENT
#define HUM_CLUSTER     ZCL_CLUSTER_MS_RELATIVE_HUMIDITY
#define MEASURED_ATTR   0x0000

/* Fresh reporting table and configured period, as after a factory reset. */
static void reset(void)
{
    stub_reset();
    memset(&reportingTab, 0, sizeof(reportingTab));
    config.read_sensors_period = DEFAULT_READ_SENSORS_PERIOD;
}

static void add_entry(int slot, u16 cluster, u16 min_interval, u16 max_interval)
{
    zclCfgReportRec_t rec;

    memset(&rec, 0, sizeof(rec));
    rec.attrID = MEASURED_ATTR;
    rec.dataType = ZCL_DATA_TYPE_INT16;
    rec.minReportInt = min_interval;
    rec.maxReportInt = max_interval;
    rec.reportableChange[0] = 10;

    zcl_reportCfgInfoEntryUpdate(&reportingTab.reportCfgInfo[slot], 1, 0x0104, cluster, &rec);
}

/* Expected values are the documented contract of the current implementation:
 * read_sensor_period is the smaller of the two selected intervals (or the
 * configured period), and the acquisition threshold is 95 % of it. */
static void expect(const char *name, u16 interval_s, u32 threshold_ms)
{
    u16 period = app_sensor_get_period();
    u32 got = g_appCtx.read_sensor_period95p;
    char detail[128];

    snprintf(detail, sizeof(detail), "period %u s, threshold %u ms", period, got);
    t_check(name, T_EXPECT_PASS,
            period == interval_s && got == threshold_ms, detail);
}

int main(void)
{
    /* The four documented cases from the task description. */
    reset();
    add_entry(0, TEMP_CLUSTER, 30, 300);
    add_entry(1, HUM_CLUSTER, 60, 300);
    expect("acquisition/temperature 30 s, humidity 60 s", 30, 28500);

    reset();
    add_entry(0, TEMP_CLUSTER, 30, 300);
    add_entry(1, HUM_CLUSTER, 10, 300);
    expect("acquisition/temperature 30 s, humidity 10 s", 10, 9500);

    reset();
    add_entry(0, TEMP_CLUSTER, 10, 300);
    add_entry(1, HUM_CLUSTER, 30, 300);
    expect("acquisition/temperature 10 s, humidity 30 s", 10, 9500);

    reset();
    add_entry(0, TEMP_CLUSTER, 900, 3600);
    add_entry(1, HUM_CLUSTER, 900, 3600);
    expect("acquisition/both 900 s: configured fallback", 10, 9500);

    /* Fallbacks and missing configuration. */
    reset();
    g_stub.binding = 0;
    add_entry(0, TEMP_CLUSTER, 30, 300);
    add_entry(1, HUM_CLUSTER, 60, 300);
    expect("acquisition/no binding: configured fallback", 10, 9500);

    reset();
    expect("acquisition/no reporting configuration: configured fallback", 10, 9500);

    reset();
    add_entry(0, TEMP_CLUSTER, 30, 0xFFFF);
    add_entry(1, HUM_CLUSTER, 60, 0xFFFF);
    expect("acquisition/reporting disabled (max 0xFFFF): configured fallback", 10, 9500);

    reset();
    config.read_sensors_period = 30;
    add_entry(0, TEMP_CLUSTER, 900, 3600);
    add_entry(1, HUM_CLUSTER, 1200, 3600);
    expect("acquisition/configured fallback honours config, not defaults", 30, 28500);

    /* Boundary values around READ_SENSORS_PERIOD_MAX (600 s). */
    reset();
    add_entry(0, TEMP_CLUSTER, READ_SENSORS_PERIOD_MAX, 3600);
    add_entry(1, HUM_CLUSTER, 900, 3600);
    expect("acquisition/min 600 s (limit) is accepted", 600, 570000);

    reset();
    add_entry(0, TEMP_CLUSTER, READ_SENSORS_PERIOD_MAX + 1, 3600);
    add_entry(1, HUM_CLUSTER, READ_SENSORS_PERIOD_MAX + 1, 3600);
    expect("acquisition/min 601 s (over limit) falls back", 10, 9500);

    /* minInterval special values. */
    reset();
    add_entry(0, TEMP_CLUSTER, 0, 300);
    add_entry(1, HUM_CLUSTER, 0, 300);
    expect("acquisition/min 0: maxInterval selects the period", 300, 285000);

    reset();
    add_entry(0, TEMP_CLUSTER, 0xFFFF, 0);
    add_entry(1, HUM_CLUSTER, 0xFFFF, 0);
    expect("acquisition/min 0xFFFF, max 0: configured fallback", 10, 9500);

    /* Asymmetric and single-cluster configurations. */
    reset();
    add_entry(0, TEMP_CLUSTER, 30, 300);
    add_entry(1, HUM_CLUSTER, 900, 3600);
    expect("acquisition/temperature 30 s, humidity 900 s", 30, 28500);

    /* Only one cluster configured: the other selection stays 0, so
     * min(p_temp, p_hum) is 0 and the configured period wins. Recorded as
     * current behaviour; not one of the defects listed for F01. */
    reset();
    add_entry(0, TEMP_CLUSTER, 30, 300);
    expect("acquisition/temperature only: missing cluster forces fallback", 10, 9500);

    reset();
    add_entry(0, HUM_CLUSTER, 45, 300);
    expect("acquisition/humidity only: missing cluster forces fallback", 10, 9500);

    /* Integer arithmetic of the 95 % threshold. */
    reset();
    add_entry(0, TEMP_CLUSTER, 5, 300);
    add_entry(1, HUM_CLUSTER, 30, 300);
    expect("acquisition/min 5 s: 95 % in integer arithmetic", 5, 4750);

    /* Side effect on the poll rate: requested while no timer is scheduled. */
    reset();
    add_entry(0, TEMP_CLUSTER, 30, 300);
    app_sensor_get_period();
    int first = g_stub.n_poll;
    ev_timer_event_t scheduled;                     /* stands for the live timer */
    g_appCtx.timerSetPollRateEvt = &scheduled;
    app_sensor_get_period();
    char detail[64];
    snprintf(detail, sizeof(detail), "app_setPollRate calls: %d with no timer, %d after",
             first, g_stub.n_poll);
    t_check("acquisition/poll rate requested only while none is scheduled",
            T_EXPECT_PASS, first == 1 && g_stub.n_poll == 1, detail);

    return t_finish("acquisition");
}
