/*
 * battery_test.c - regression tests for the battery percentage calculation
 * in src/app_battery.c (get_battery_level()).
 *
 * The production file is included so the static function is reachable; the ADC
 * and the ZCL attribute write are stubbed. The values the ZCL attribute takes
 * are in units of 0.5 % (zcl.h: "0% - 0x0, 50% - 0x64, 100% - 0xc8"), so the
 * raw result 50 means 25 %.
 *
 * F06.1 corrected the arithmetic. The expected values below are the corrected
 * map, not the historical ones: the scale is the exact 900 mV / 200 steps of
 * the documented 2200..3100 mV window, and 0xC8 is reached at MAX_VBAT_MV.
 */
#include "app_main.h"
#include "result.h"

#include "../../src/app_battery.c"

#include <stdio.h>

static u16 adc_mv;
static int nadc;

typedef struct {
    u16 cluster;
    u16 attr;
    u8  value;
} attr_write_t;

static attr_write_t writes[8];
static int nwrites;

u16 drv_get_adc_data(void)
{
    nadc++;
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

/*
 * Reference model, derived independently of the implementation: the declared
 * window is MAX_VBAT_MV - MIN_VBAT_MV, the attribute has 0xC8 = 200
 * half-percent units, so one unit is (MAX - MIN) / 0xC8 = 4.5 mV and the exact
 * scale is 200 / 900 = 2 / 9 unit per mV. Written in the reduced form, which
 * the implementation does not use, so a systematic rounding error would show.
 */
static unsigned reference_level(uint32_t mv)
{
    if (mv <= MIN_VBAT_MV)
        return 0;
    if (mv >= MAX_VBAT_MV)
        return 0xC8;
    return (unsigned)(((mv - MIN_VBAT_MV) * 2u) / 9u);
}

/* Raw attribute value -> percentage with one decimal, for the log. */
static void level_detail(char *buf, size_t size, uint32_t mv)
{
    unsigned raw = get_battery_level((u16)mv);

    snprintf(buf, size, "%u mV -> %u (%.1f %%)", (unsigned)mv, raw, raw / 2.0);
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

    /* Baseline vectors of the corrected map. */
    check_level("battery/2200 mV is 0", 2200, 0);
    check_level("battery/2400 mV is 44 (22 %)", 2400, 44);
    check_level("battery/2500 mV is 66 (33 %)", 2500, 66);
    check_level("battery/2800 mV is 133 (66.5 %)", 2800, 133);
    check_level("battery/3000 mV is 177 (88.5 %), not full", 3000, 177);
    check_level("battery/3100 mV is 200 (100 %)", 3100, 200);

    /* Underflow protection below the lower anchor and integer truncation. */
    check_level("battery/0 mV is 0", 0, 0);
    check_level("battery/1500 mV is 0", 1500, 0);
    check_level("battery/2199 mV is 0", 2199, 0);
    check_level("battery/2201 mV is 0 (truncated to 0 units)", 2201, 0);
    check_level("battery/2204 mV is 0 (truncated)", 2204, 0);
    check_level("battery/2205 mV is 1 (first unit)", 2205, 1);
    check_level("battery/2299 mV is 22", 2299, 22);
    check_level("battery/2401 mV is 44 (truncated)", 2401, 44);
    check_level("battery/2503 mV is 67 (truncated)", 2503, 67);
    check_level("battery/2999 mV is 177 (truncated)", 2999, 177);

    /* Saturation boundaries. */
    check_level("battery/3101 mV is capped at 200", 3101, 200);
    check_level("battery/4000 mV is capped at 200", 4000, 200);
    check_level("battery/65535 mV is capped at 200", 65535, 200);

    /* Midpoint: the middle of the declared window is exactly 50.0 %. */
    check_level("battery/2650 mV is 100 (exactly 50 %)", 2650, 100);

    /* Field observation: 2899 mV with two freshly charged NiMH cells. A golden
     * vector for the map, not a calibration and not a state of charge. */
    check_level("battery/2899 mV is 155 (77.5 %), the field observation",
                2899, 155);

    /* Known defect 1, corrected in F06.1: 100 % used to be reached at 3000 mV
     * because (MAX - MIN) / 0xC8 truncated 4.5 mV to 4 mV per unit. */
    {
        unsigned first_full = 0;

        for (uint32_t mv = 0; mv <= 0xFFFFu; mv++) {
            if (get_battery_level((u16)mv) == 0xC8) {
                first_full = (unsigned)mv;
                break;
            }
        }

        snprintf(detail, sizeof(detail), "first 100 %% at %u mV (limit %u mV)",
                 first_full, MAX_VBAT_MV);
        t_check("battery/saturation starts at MAX_VBAT_MV, not earlier",
                T_EXPECT_PASS, first_full == MAX_VBAT_MV, detail);
    }

    /* Known defect 2, corrected in F06.1: the last millivolt below the limit
     * is not full. */
    {
        unsigned level = get_battery_level(MAX_VBAT_MV - 1);

        snprintf(detail, sizeof(detail), "%u mV -> %u (%.1f %%)",
                 (unsigned)(MAX_VBAT_MV - 1), level, level / 2.0);
        t_check("battery/one mV below the limit is not 100 %", T_EXPECT_PASS,
                level < 0xC8, detail);
    }

    /*
     * Exhaustive: exactness against the reference model, monotonicity, range,
     * step size and coverage over every uint16_t input.
     *
     * The loop counter is uint32_t on purpose: a u16 counter would wrap at
     * 65535 and never terminate the loop.
     */
    {
        int exact = 1, mono = 1, range = 1, step = 1, covered = 1;
        unsigned previous = 0;
        unsigned transitions = 0;

        for (uint32_t mv = 0; mv <= 0xFFFFu; mv++) {
            unsigned got = get_battery_level((u16)mv);
            unsigned ref = reference_level(mv);

            if (got != ref && exact) {
                snprintf(detail, sizeof(detail),
                         "exactness: %u mV -> %u, reference %u",
                         (unsigned)mv, got, ref);
                exact = 0;
            }
            if (got < previous && mono) {
                snprintf(detail, sizeof(detail),
                         "monotonicity: %u mV -> %u after %u",
                         (unsigned)mv, got, previous);
                mono = 0;
            }
            if (got > 0xC8 && range) {
                snprintf(detail, sizeof(detail),
                         "range: %u mV -> %u", (unsigned)mv, got);
                range = 0;
            }
            if (got > previous + 1 && step) {
                snprintf(detail, sizeof(detail),
                         "step: %u mV jumps %u -> %u",
                         (unsigned)mv, previous, got);
                step = 0;
            }
            if (got != previous)
                transitions++;

            previous = got;
        }

        /* 0..0xC8 is 201 levels, so a monotone non-decreasing map that visits
         * them all changes value exactly 200 times. */
        if (transitions != 0xC8) {
            snprintf(detail, sizeof(detail), "%u transitions over 65536 inputs",
                     transitions);
            covered = 0;
        }

        t_check("battery/all 65536 inputs match the reference map",
                T_EXPECT_PASS, exact, exact ? "exact everywhere" : detail);
        snprintf(detail, sizeof(detail), "last level %u", previous);
        t_check("battery/monotonic over all 65536 inputs", T_EXPECT_PASS, mono,
                mono ? "non-decreasing" : detail);
        t_check("battery/result never exceeds 0xC8", T_EXPECT_PASS, range,
                range ? "0..0xC8" : detail);
        t_check("battery/no step larger than one unit", T_EXPECT_PASS, step,
                step ? "slope <= 1 unit per mV" : detail);
        t_check("battery/all 201 levels reachable", T_EXPECT_PASS, covered,
                covered ? "0..200 visited once each" : detail);
    }

    /* The callback: voltage attribute is mV/100 truncated to uint8_t, the
     * percentage is the corrected map of the same sample, and both are written
     * in that order from one ADC read. */
    nwrites = 0;
    nadc = 0;
    adc_mv = 2450;
    batteryCb(NULL);
    snprintf(detail, sizeof(detail), "%d writes, %d reads: voltage %u, percentage %u",
             nwrites, nadc, nwrites > 0 ? writes[0].value : 0,
             nwrites > 1 ? writes[1].value : 0);
    t_check("battery/batteryCb publishes voltage then percentage", T_EXPECT_PASS,
            nwrites == 2 && nadc == 1 &&
            writes[0].cluster == ZCL_CLUSTER_GEN_POWER_CFG &&
            writes[0].attr == ZCL_ATTRID_BATTERY_VOLTAGE && writes[0].value == 24 &&
            writes[1].cluster == ZCL_CLUSTER_GEN_POWER_CFG &&
            writes[1].attr == ZCL_ATTRID_BATTERY_PERCENTAGE_REMAINING &&
            writes[1].value == 55, detail);

    /* Voltage is truncated to whole 100 mV steps; the percentage is not. */
    nwrites = 0;
    nadc = 0;
    adc_mv = 2299;
    batteryCb(NULL);
    snprintf(detail, sizeof(detail), "2299 mV -> voltage %u, percentage %u",
             nwrites > 0 ? writes[0].value : 0, nwrites > 1 ? writes[1].value : 0);
    t_check("battery/batteryCb truncates voltage to mV/100", T_EXPECT_PASS,
            nwrites == 2 && nadc == 1 && writes[0].value == 22 &&
            writes[1].value == 22, detail);

    /* Below the minimum: 0 %, and the callback still publishes both. */
    nwrites = 0;
    nadc = 0;
    adc_mv = 2000;
    batteryCb(NULL);
    snprintf(detail, sizeof(detail), "2000 mV -> voltage %u, percentage %u",
             nwrites > 0 ? writes[0].value : 0, nwrites > 1 ? writes[1].value : 0);
    t_check("battery/batteryCb below the minimum reports 0 %", T_EXPECT_PASS,
            nwrites == 2 && nadc == 1 && writes[0].value == 20 &&
            writes[1].value == 0, detail);

    /* One sample per call: the callback does not average across invocations. */
    nwrites = 0;
    nadc = 0;
    adc_mv = 2800;
    batteryCb(NULL);
    batteryCb(NULL);
    snprintf(detail, sizeof(detail), "%d reads for 2 calls", nadc);
    t_check("battery/batteryCb samples once per call", T_EXPECT_PASS,
            nadc == 2 && nwrites == 4, detail);

    return t_finish("battery");
}
