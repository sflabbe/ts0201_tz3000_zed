/*
 * profile_test.c - 24-hour reporting profile, reproducible, before and after.
 *
 * Not a pass/fail gate: this measures. tests/run.sh builds it twice, once
 * against tests/profile/baseline/zcl_reporting_pre_f041.c (the F04.0 baseline,
 * frozen reference data) and once against the production
 * src/zigbee/zcl/zcl_reporting.c, then prints both tables so the two can be
 * compared on identical input.
 *
 * Profile: the deployed configuration.
 *   temperature 0x0402/0x0000  min 10 s  max 300 s  reportable change 5
 *   humidity    0x0405/0x0000  min 30 s  max 300 s  reportable change 100
 *   acquisition = 95% of min(10, 30) = 9.5 s, as app_sensor_get_period() sets it
 *
 * Window: 24 h of simulated milliseconds. A submission counts when it happens at
 * or before t = 86400 s; the boundary is inclusive and identical for both
 * builds, so a difference in the table is a difference in behaviour, not in the
 * crop point.
 *
 * Timer model follows tl_zigbee_sdk/proj/os/ev_timer.c: ev_on_timer() sets
 * period and timeout, and each advance counts timeout down. A "wake" is one
 * pass through the event loop, i.e. one wake-up the real device would sleep
 * between: one per acquisition sample and one per timer expiry.
 */
#include "zcl_include.h"
#include ZCL_REPORTING_C

#include <stdlib.h>
#include <string.h>

#define MAXT        24
#define MAX_SEND    400000

static double now_ms;
static ev_timer_event_t *timer_q[MAXT];
static double timer_due[MAXT];

static long stat_sample_wakes;
static long stat_timer_wakes;
static long stat_slot_wakes;        /* reporting table timer callbacks */
static long stat_min_expiries;      /* of those, armed for <= minInterval */
static long stat_disp_wakes;        /* dispatcher (batching delay) callbacks */
static long stat_acquisitions;
static long stat_cmds;
static long stat_failures;

u32 clock_time(void) { return (u32)now_ms; }

void ev_on_timer(ev_timer_event_t *e, u32 ms)
{
    e->period = ms;
    e->timeout = ms;

    for (int i = 0; i < MAXT; i++) {
        if (!timer_q[i]) {
            timer_q[i] = e;
            timer_due[i] = now_ms + ms;
            return;
        }
    }
    abort();
}

void ev_unon_timer(ev_timer_event_t *e)
{
    for (int i = 0; i < MAXT; i++) {
        if (timer_q[i] == e) {
            timer_q[i] = NULL;
        }
    }
}

bool ev_timer_exist(ev_timer_event_t *e)
{
    for (int i = 0; i < MAXT; i++) {
        if (timer_q[i] == e) {
            return TRUE;
        }
    }
    return FALSE;
}

static s16 temp_val, hum_val;
static zclAttrInfo_t attr_info[2];

zclAttrInfo_t *zcl_findAttribute(u8 ep, u16 cluster, u16 attr)
{
    (void)ep; (void)attr;
    if (cluster == ZCL_CLUSTER_MS_TEMPERATURE_MEASUREMENT) return &attr_info[0];
    if (cluster == ZCL_CLUSTER_MS_RELATIVE_HUMIDITY)         return &attr_info[1];
    return NULL;
}

u8 zcl_getAttrSize(u8 type, u8 *data) { (void)type; (void)data; return 2; }
u8 zcl_getDataTypeLen(u8 type) { (void)type; return 2; }
bool zcl_analogDataType(u8 type) { return (type == ZCL_DATA_TYPE_INT16 || type == ZCL_DATA_TYPE_UINT16); }
bool zb_bindingTblSearched(u16 cluster, u8 ep) { (void)cluster; (void)ep; return TRUE; }
bool zb_isDeviceJoinedNwk(void) { return TRUE; }
int zcl_reportingTab_restore(void) { return 1; }
int zcl_reportingTab_save(void) { return NV_SUCC; }

typedef struct { double t; u16 cluster; s16 v; } rec_t;

static rec_t *rec;
static long  rec_num;
static int   fail_every;            /* fail every Nth submission, 0 = never */
static long  submit_n;

u8 zcl_sendReportAttrsCmd(u8 ep, epInfo_t *dst, u8 ddr, u8 dir, u16 cluster, zclReportCmd_t *report)
{
    (void)ep; (void)dst; (void)ddr; (void)dir;

    u8 status = ZCL_STA_SUCCESS;

    submit_n++;
    if (fail_every && (submit_n % fail_every) == 0) {
        status = ZCL_STA_INSUFFICIENT_SPACE;
        stat_failures++;
    }
    stat_cmds++;

    if (status == ZCL_STA_SUCCESS) {
        for (int i = 0; i < report->numAttr; i++) {
            if (rec_num < MAX_SEND) {
                rec[rec_num].t = now_ms;
                rec[rec_num].cluster = cluster;
                rec[rec_num].v = (s16)(report->attrList[i].attrData[0] |
                                       (report->attrList[i].attrData[1] << 8));
            }
            rec_num++;
        }
    }

    return status;
}

/* ---- input traces -------------------------------------------------- */
enum { S_CONST, S_RAMP_SLOW, S_RAMP_FAST, S_TR_1, S_TR_3, S_NOISE_LO, S_NOISE_HI };

static int      scen_mode;
static double   sample_period_ms;
static double   sample_next_ms;
static long     sample_idx;
static unsigned rng_state;

static unsigned rnd(void)
{
    rng_state = rng_state * 1103515245u + 12345u;
    return (rng_state >> 16) & 0x7FFF;
}
static int noise(int amp) { return (int)(rnd() % (unsigned)(2 * amp + 1)) - amp; }

static void sample_values(void)
{
    double t_s = (double)sample_idx * sample_period_ms / 1000.0;

    switch (scen_mode) {
    case S_CONST:
        temp_val = 2150; hum_val = 4500;
        break;
    case S_RAMP_SLOW:
        temp_val = (s16)(2150 + (int)(t_s / 3600.0) * 5);
        hum_val  = (s16)(4500 + (int)(t_s / 3600.0) * 100);
        break;
    case S_RAMP_FAST:
        temp_val = (s16)(2150 + (int)(t_s / 100.0) * 5);
        hum_val  = (s16)(4500 + (int)(t_s / 100.0) * 100);
        break;
    case S_TR_1:
        if ((sample_idx % 63) == 0) { temp_val = (s16)(2150 + 50); hum_val = (s16)(4500 + 200); }
        else                        { temp_val = 2150;            hum_val = 4500; }
        break;
    case S_TR_3:
        if ((sample_idx % 63) < 3)  { temp_val = (s16)(2150 + 50); hum_val = (s16)(4500 + 200); }
        else                        { temp_val = 2150;            hum_val = 4500; }
        break;
    case S_NOISE_LO:
        temp_val = (s16)(2150 + noise(3));
        hum_val  = (s16)(4500 + noise(50));
        break;
    case S_NOISE_HI:
        temp_val = (s16)(2150 + noise(8));
        hum_val  = (s16)(4500 + noise(150));
        break;
    }

    sample_idx++;
    stat_acquisitions++;
}

static void setup(void)
{
    memset(&reportingTab, 0, sizeof(reportingTab));
    memset(reportTimer, 0, sizeof(reportTimer));
    memset(&reportingTimer, 0, sizeof(reportingTimer));
    memset(timer_q, 0, sizeof(timer_q));

    rec_num = 0;
    submit_n = 0;
    stat_failures = 0;
    stat_acquisitions = 0;
    stat_sample_wakes = 0;
    stat_timer_wakes = 0;
    stat_slot_wakes = 0;
    stat_min_expiries = 0;
    stat_disp_wakes = 0;
    stat_cmds = 0;

    now_ms = 0;
    sample_next_ms = 0;
    sample_idx = 0;
    rng_state = 12345;
    sample_period_ms = 9500.0;
    temp_val = 2150;
    hum_val = 4500;

    attr_info[0].id = 0x0000; attr_info[0].type = ZCL_DATA_TYPE_INT16;
    attr_info[0].access = 0;  attr_info[0].data = (u8 *)&temp_val;
    attr_info[1].id = 0x0000; attr_info[1].type = ZCL_DATA_TYPE_INT16;
    attr_info[1].access = 0;  attr_info[1].data = (u8 *)&hum_val;

    zclCfgReportRec_t r;

    memset(&r, 0, sizeof(r));
    r.attrID = 0x0000; r.dataType = ZCL_DATA_TYPE_INT16;
    r.minReportInt = 10; r.maxReportInt = 300;
    r.reportableChange[0] = 5;
    zcl_reportCfgInfoEntryUpdate(&reportingTab.reportCfgInfo[0], 1, 0x0104,
                                 ZCL_CLUSTER_MS_TEMPERATURE_MEASUREMENT, &r);

    memset(&r, 0, sizeof(r));
    r.attrID = 0x0000; r.dataType = ZCL_DATA_TYPE_INT16;
    r.minReportInt = 30; r.maxReportInt = 300;
    r.reportableChange[0] = 100;
    zcl_reportCfgInfoEntryUpdate(&reportingTab.reportCfgInfo[1], 1, 0x0104,
                                 ZCL_CLUSTER_MS_RELATIVE_HUMIDITY, &r);
}

static void run(double t_end_ms, int mode, int fail_each)
{
    scen_mode = mode;
    setup();
    fail_every = fail_each;

    for (;;) {
        double next = sample_next_ms;
        int timer_idx = -1;

        for (int i = 0; i < MAXT; i++) {
            if (timer_q[i] && timer_due[i] < next) {
                next = timer_due[i];
                timer_idx = i;
            }
        }

        if (next > t_end_ms) {
            break;
        }

        double delta = next - now_ms;

        for (int i = 0; i < MAXT; i++) {
            if (timer_q[i]) {
                if (timer_q[i]->timeout > delta) {
                    timer_q[i]->timeout -= (u32)delta;
                } else {
                    timer_q[i]->timeout = 0;
                }
            }
        }

        now_ms = next;

        if (timer_idx >= 0) {
            ev_timer_event_t *e = timer_q[timer_idx];

            timer_q[timer_idx] = NULL;
            e->timeout = 0;
            stat_timer_wakes++;

            /* Classify the callback: the dispatcher timer carries the batching
             * delay for a command, while a reporting slot timer is either the
             * minimum interval running out or the periodic deadline. The armed
             * duration tells them apart; a retry wait is short too, so in the
             * injection row it is counted with the minimum expiries. */
            if (e == &reportingTimer) {
                stat_disp_wakes++;
            } else {
                stat_slot_wakes++;

                for (int i = 0; i < ZCL_REPORTING_TABLE_NUM; i++) {
                    if ((e == &reportTimer[i].timer) &&
                        (e->period <= (u32)reportingTab.reportCfgInfo[i].minInterval * 1000u)) {
                        stat_min_expiries++;
                    }
                }
            }

            s32 p = e->cb(e->data);
            if (p >= 0) {
                ev_on_timer(e, p ? (u32)p : e->period);
            }
        } else {
            sample_values();
            sample_next_ms += sample_period_ms;
            stat_sample_wakes++;
        }

        report_handler();
    }
}

static void measure(const char *name, int mode, int fail_each, s16 exc_t, s16 exc_h)
{
    const double day = 24.0 * 3600.0 * 1000.0;

    run(day, mode, fail_each);

    long n_t = 0, n_h = 0, sent_t = 0, sent_h = 0;
    double min_t = 1e9, max_t = 0, prev = -1;

    for (long i = 0; i < rec_num; i++) {
        if (rec[i].cluster == ZCL_CLUSTER_MS_TEMPERATURE_MEASUREMENT) {
            n_t++;
            if (rec[i].v == exc_t) sent_t++;
            if (prev >= 0) {
                double g = (rec[i].t - prev) / 1000.0;
                if (g < min_t) min_t = g;
                if (g > max_t) max_t = g;
            }
            prev = rec[i].t;
        } else {
            n_h++;
            if (rec[i].v == exc_h) sent_h++;
        }
    }

    printf("%-19s %5ld %6ld %6ld %6ld %6ld %6ld %5ld %6ld %6ld %5ld %5ld  %6.1f %7.1f\n",
           name,
           stat_acquisitions, stat_sample_wakes, stat_timer_wakes,
           stat_slot_wakes, stat_disp_wakes, stat_min_expiries,
           stat_cmds, n_t + n_h, n_t, n_h,
           stat_failures,
           min_t > 1e8 ? 0.0 : min_t, max_t);

    if (exc_t != 2150 || exc_h != 4500) {
        printf("%-19s   excursions transmitted: temp %ld, hum %ld\n", "", sent_t, sent_h);
    }
}

/* Excursion windows in the window, counted rather than assumed. The F04.0 audit
 * reported "145 of 144" because the number of windows was hard-coded as 144
 * while 145 of them start in 24 h (the one at t = 0 included). */
static long excursion_windows(int mode)
{
    const long samples = (long)(24.0 * 3600.0 * 1000.0 / 9500.0) + 1;
    long n = 0;

    for (long idx = 0; idx < samples; idx++) {
        if (mode == S_TR_1 && (idx % 63) == 0) n++;
        if (mode == S_TR_3 && (idx % 63) == 0) n++;
    }
    return n;
}

int main(int argc, char **argv)
{
    const char *label = (argc > 1) ? argv[1] : "profile";

    rec = calloc(MAX_SEND, sizeof(rec_t));
    if (!rec) return 2;

    printf("\n%s\n", label);
    printf("%-19s %5s %6s %6s %6s %6s %6s %5s %6s %6s %5s %5s  %6s %7s\n",
           "input", "acq", "sWake", "tWake", "slot", "disp", "minE", "cmds", "recs",
           "temp", "hum", "fail", "gapmin", "gapmax");
    printf("--------------------------------------------------------------------------------------------------------------\n");

    measure("constant",        S_CONST,     0, 2150, 4500);
    measure("ramp slow",       S_RAMP_SLOW, 0, 2150, 4500);
    measure("ramp fast",       S_RAMP_FAST, 0, 2150, 4500);
    measure("transient 9.5s",  S_TR_1,      0, 2200, 4700);
    measure("transient 28.5s", S_TR_3,      0, 2200, 4700);
    measure("noise +-3/+-50",  S_NOISE_LO,  0, 2150, 4500);
    measure("noise +-8/+-150", S_NOISE_HI,  0, 2150, 4500);
    measure("noise, 1 in 50",  S_NOISE_HI,  50, 2150, 4500);

    printf("\nexcursion windows in 24 h: 9.5 s = %ld, 28.5 s = %ld\n",
           excursion_windows(S_TR_1), excursion_windows(S_TR_3));
    printf("temp min 10 max 300 change 5 | hum min 30 max 300 change 100 | acq 9.5 s\n");
    printf("gapmin/gapmax = temperature submission-to-submission spacing, seconds\n");

    free(rec);
    return 0;
}
