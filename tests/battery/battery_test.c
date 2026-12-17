/*
 * battery_test.c - regression tests for the battery percentage calculation
 * in src/app_battery.c (get_battery_level(), lines 7-18).
 *
 * The production file is included so the static function is reachable; the ADC
 * and the ZCL attribute write are stubbed. The values the ZCL attribute takes
 * are in units of 0.5 % (zcl.h: "0% - 0x0, 50% - 0x64, 100% - 0xc8"), so the
 * raw result 50 means 25 %.
 *
 * The calculation is not corrected in F01.
 */
#include "app_main.h"
#include "result.h"

#include "../../src/app_battery.c"

#include <stdio.h>

static u16 adc_mv;

typedef struct {
    u16 cluster;
    u16 attr;
    u8  value;
} attr_write_t;

static attr_write_t writes[8];
static int nwrites;

u16 drv_get_adc_data(void)
{
    return adc_mv;
}

status_t zcl_setAttrVal(u8 endpoint, u16 clusterId, u16 attrId, u8 *val)
{
    (void)endpoint;

    if (nwrites < (int)(sizeof(writes) / sizeof(writes[0]))) {
        writes[nwrites].cluster = clusterId;
        writes[nwrites].attr = attrId;
        writes[nwrites].value = *val;
    }
    nwrites++;

    return 0;
}

/* Raw attribute value -> percentage with one decimal, for the log. */
static void level_detail(char *buf, size_t size, u16 mv)
{
    unsigned raw = get_battery_level(mv);

    snprintf(buf, size, "%u mV -> %u (%.1f %%)", mv, raw, raw / 2.0);
}

static int check_level(const char *name, u16 mv, unsigned expected)
{
    unsigned got = get_battery_level(mv);
    char detail[64];

    level_detail(detail, sizeof(detail), mv);
    t_check(name, T_EXPECT_PASS, got == expected, detail);

    return got == expected;
}

int main(void)
{
    char detail[96];

    /* The documented limit pair. */
    t_check("battery/limits are 2200..3100 mV", T_EXPECT_PASS,
            MIN_VBAT_MV == 2200 && MAX_VBAT_MV == 3100,
            "MIN_VBAT_MV 2200, MAX_VBAT_MV 3100");

    /* Values reported by the previous host tests. */
    check_level("battery/2200 mV is 0", 2200, 0);
    check_level("battery/2400 mV is 50 (25 %)", 2400, 50);
    check_level("battery/2500 mV is 75 (37.5 %)", 2500, 75);
    check_level("battery/2800 mV is 150 (75 %)", 2800, 150);
    check_level("battery/3000 mV is 200 (100 %)", 3000, 200);
    check_level("battery/3100 mV is 200 (100 %)", 3100, 200);

    /* Bounds and integer truncation of the 4 mV divisor. */
    check_level("battery/0 mV is 0", 0, 0);
    check_level("battery/2199 mV is 0", 2199, 0);
    check_level("battery/2201 mV is 0 (truncated to 0 units)", 2201, 0);
    check_level("battery/2203 mV is 0 (truncated)", 2203, 0);
    check_level("battery/2204 mV is 1 (4 mV per unit)", 2204, 1);
    check_level("battery/2401 mV is 50 (divisor truncation)", 2401, 50);
    check_level("battery/2503 mV is 75 (divisor truncation)", 2503, 75);
    check_level("battery/2999 mV is 199", 2999, 199);
    check_level("battery/4000 mV is capped at 200", 4000, 200);

    /* Monotonicity over the whole conversion range. */
    {
        int ok = 1;
        unsigned previous = get_battery_level(2000);

        for (u16 mv = 2000; mv <= 4200; mv++) {
            unsigned level = get_battery_level(mv);
            if (level < previous) {
                snprintf(detail, sizeof(detail), "decrease at %u mV: %u -> %u",
                         mv, previous, level);
                ok = 0;
                break;
            }
            previous = level;
        }
        t_check("battery/monotonic over 2000..4200 mV", T_EXPECT_PASS, ok,
                ok ? "non-decreasing" : detail);
    }

    /* Known defect: 100 % is reached at 3000 mV, before MAX_VBAT_MV, because
     * (MAX - MIN) / 0xC8 = 900 / 200 truncates to 4 mV per unit. */
    {
        unsigned first_full = 0;

        for (u16 mv = 2200; mv <= 3100; mv++) {
            if (get_battery_level(mv) == 0xC8) {
                first_full = mv;
                break;
            }
        }

        snprintf(detail, sizeof(detail), "first 100 %% at %u mV (limit %u mV)",
                 first_full, MAX_VBAT_MV);
        t_check("battery/saturation starts at MAX_VBAT_MV, not earlier",
                T_EXPECT_XFAIL, first_full == MAX_VBAT_MV, detail);
    }

    /* Same defect seen from the documented limit: 3099 mV is not full. */
    {
        unsigned level = get_battery_level(3099);

        snprintf(detail, sizeof(detail), "3099 mV -> %u (%.1f %%)", level, level / 2.0);
        t_check("battery/one mV below the limit is not 100 %", T_EXPECT_XFAIL,
                level < 0xC8, detail);
    }

    /* The callback: voltage attribute is mV/100 truncated to uint8_t. */
    nwrites = 0;
    adc_mv = 2450;
    batteryCb(NULL);
    snprintf(detail, sizeof(detail), "%d writes: voltage %u, percentage %u",
             nwrites, nwrites > 0 ? writes[0].value : 0,
             nwrites > 1 ? writes[1].value : 0);
    t_check("battery/batteryCb publishes voltage and percentage", T_EXPECT_PASS,
            nwrites == 2 &&
            writes[0].cluster == ZCL_CLUSTER_GEN_POWER_CFG &&
            writes[0].attr == ZCL_ATTRID_BATTERY_VOLTAGE && writes[0].value == 24 &&
            writes[1].attr == ZCL_ATTRID_BATTERY_PERCENTAGE_REMAINING &&
            writes[1].value == 62, detail);

    /* Voltage is truncated to whole 100 mV steps. */
    nwrites = 0;
    adc_mv = 2299;
    batteryCb(NULL);
    snprintf(detail, sizeof(detail), "2299 mV -> voltage %u, percentage %u",
             nwrites > 0 ? writes[0].value : 0, nwrites > 1 ? writes[1].value : 0);
    t_check("battery/batteryCb truncates voltage to mV/100", T_EXPECT_PASS,
            nwrites == 2 && writes[0].value == 22 && writes[1].value == 24, detail);

    /* Below the minimum: 0 %, and the callback still publishes. */
    nwrites = 0;
    adc_mv = 2000;
    batteryCb(NULL);
    snprintf(detail, sizeof(detail), "2000 mV -> voltage %u, percentage %u",
             nwrites > 0 ? writes[0].value : 0, nwrites > 1 ? writes[1].value : 0);
    t_check("battery/batteryCb below the minimum reports 0 %", T_EXPECT_PASS,
            nwrites == 2 && writes[0].value == 20 && writes[1].value == 0, detail);

    return t_finish("battery");
}
