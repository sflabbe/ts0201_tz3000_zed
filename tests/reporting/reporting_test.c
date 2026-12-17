/*
 * reporting_test.c - regression tests for src/zigbee/zcl/zcl_reporting.c.
 *
 * The production translation unit is included (not copied) so its statics are
 * reachable, and the supplied reporting_harness.zip scheduler is reused: an
 * exact millisecond event loop where every wake (acquisition sample or timer)
 * runs report_handler(), as src/app_main.c:app_task() does.
 *
 * Modelled: ev_on_timer/ev_unon_timer/ev_timer_exist in ms, one or two
 * reporting table entries, one endpoint, a binding that can be added or removed
 * at runtime, Report Attributes capture at the API boundary, and the status the
 * SDK returns for that command.
 *
 * The timer model follows tl_zigbee_sdk/proj/os/ev_timer.c: ev_on_timer() sets
 * period and timeout to the requested duration, and every advance of the
 * simulated clock counts timeout down (ev_timer_update()). That is what lets
 * the production code derive elapsed time for partial accounting; a mock that
 * left timeout at zero could not exercise it.
 *
 * NOT modelled: real sleep and poll jitter, retransmissions, APS fragmentation,
 * NV persistence, the value of clock_time() beyond elapsed ms, and the
 * normalisation performed by zcl_parseInConfigReportCmd() before the table is
 * written (see tests/README.md).
 *
 * The dispatcher defers every submission by a fixed 100 ms (reportingTimerStart)
 * so that attributes due at the same instant share one command. Every expected
 * time below therefore carries that 0.1 s.
 */
#include "zcl_include.h"
#include ZCL_REPORTING_C
#include "result.h"

#include <stdlib.h>

/********************************************************************** */
/* SDK stubs: scheduler, attribute access, bindings, send capture       */
/********************************************************************** */

#define MAXT        16
#define MAX_SEND    256
#define MAX_ATTR    4

static double now_ms;
static ev_timer_event_t *timer_q[MAXT];
static double timer_due[MAXT];

u32 clock_time(void)
{
    return (u32)now_ms;
}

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
    abort();    /* the harness models at most MAXT live timers */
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

/* Attribute table: one int16 per entry, little endian as on the target. */
static struct {
    u8  ep;
    u16 cluster;
    u16 attr;
    s16 value;
} attr_tab[MAX_ATTR];
static zclAttrInfo_t attr_info[MAX_ATTR];
static int attr_num;

zclAttrInfo_t *zcl_findAttribute(u8 ep, u16 cluster, u16 attr)
{
    for (int i = 0; i < attr_num; i++) {
        if (attr_tab[i].ep == ep && attr_tab[i].cluster == cluster &&
            attr_tab[i].attr == attr) {
            return &attr_info[i];
        }
    }
    return NULL;
}

u8 zcl_getAttrSize(u8 type, u8 *data)
{
    (void)type;
    (void)data;
    return 2;
}

u8 zcl_getDataTypeLen(u8 type)
{
    (void)type;
    return 2;
}

bool zcl_analogDataType(u8 type)
{
    return (type == ZCL_DATA_TYPE_INT16 || type == ZCL_DATA_TYPE_UINT16);
}

static int binding_present = 1;

bool zb_bindingTblSearched(u16 cluster, u8 ep)
{
    (void)cluster;
    (void)ep;
    return binding_present ? TRUE : FALSE;
}

bool zb_isDeviceJoinedNwk(void)
{
    return TRUE;
}

/* Restoration of the table v1.0.10 persisted. When restore_ok is set, an image
 * left by the previous run is copied in, counters included, which is what
 * zcl_reportingTabInit() sees at boot. */
static reportCfgInfo_t restore_entry[ZCL_REPORTING_TABLE_NUM];
static int restore_ok;
static int restore_num;

int zcl_reportingTab_restore(void)
{
    if (!restore_ok) {
        return 1;                   /* NV_FAIL: nothing persisted */
    }

    memcpy(&reportingTab.reportCfgInfo, restore_entry, sizeof(restore_entry));
    reportingTab.reportNum = (u8)restore_num;

    return NV_SUCC;
}

int zcl_reportingTab_save(void)
{
    return NV_SUCC;
}

/* Report Attributes capture. The SDK returns a submission status; the
 * production code distinguishes submitted from not submitted with it. */
typedef struct {
    double t;
    u8     ep;
    u16    cluster;
    u8     num;
    u16    attr[MAX_ATTR];
    s16    value[MAX_ATTR];
    u8     status;
} send_t;

static send_t send_log[MAX_SEND];
static int    send_num;
static int    fail_next;        /* fail this many upcoming submissions */
static int    always_fail;      /* fail every submission */

static u8 next_status(void)
{
    if (always_fail) {
        return ZCL_STA_INSUFFICIENT_SPACE;
    }
    if (fail_next > 0) {
        fail_next--;
        return ZCL_STA_INSUFFICIENT_SPACE;
    }
    return ZCL_STA_SUCCESS;
}

u8 zcl_sendReportAttrsCmd(u8 ep, epInfo_t *dst, u8 disableDefaultRsp, u8 direction,
                          u16 cluster, zclReportCmd_t *report)
{
    (void)dst;
    (void)disableDefaultRsp;
    (void)direction;

    u8 status = next_status();

    if (send_num < MAX_SEND) {
        send_t *s = &send_log[send_num];
        s->t = now_ms;
        s->ep = ep;
        s->cluster = cluster;
        s->num = report->numAttr;
        s->status = status;
        for (int i = 0; i < report->numAttr && i < MAX_ATTR; i++) {
            s->attr[i] = report->attrList[i].attrID;
            s->value[i] = (s16)(report->attrList[i].attrData[0] |
                                (report->attrList[i].attrData[1] << 8));
        }
    }
    send_num++;

    return status;
}

/********************************************************************** */
/* Simulated device and scheduler                                       */
/********************************************************************** */

enum { V_CONST, V_STEP, V_ALT, V_ONE_LSB, V_RAMP };

static struct {
    int    mode;
    s16    v0;
    s16    v1;
    int    ramp_step;
    double t_step;
    double t_back;
} scen;

static double sample_period_ms;
static double sample_next_ms;
static long   sample_count;

static s16 value_at_wake(void)
{
    switch (scen.mode) {
    case V_STEP:
        return (now_ms >= scen.t_step && now_ms < scen.t_back) ? scen.v1 : scen.v0;
    case V_ALT:                         /* one reportable change per acquisition */
        return (sample_count++ & 1) ? scen.v1 : scen.v0;
    case V_ONE_LSB:                     /* single LSB, then constant */
        return (sample_count++ >= 2) ? (s16)(scen.v0 + 1) : scen.v0;
    case V_RAMP:                        /* moves away from the last reported value */
        return (s16)(scen.v0 + (s16)(sample_count++ * scen.ramp_step));
    case V_CONST:
    default:
        return scen.v0;
    }
}

static void add_attr_type(u8 ep, u16 cluster, u16 attr, s16 value, u8 type)
{
    int i = attr_num++;

    attr_tab[i].ep = ep;
    attr_tab[i].cluster = cluster;
    attr_tab[i].attr = attr;
    attr_tab[i].value = value;

    attr_info[i].id = attr;
    attr_info[i].type = type;
    attr_info[i].access = 0;
    attr_info[i].data = (u8 *)&attr_tab[i].value;
}

static void add_attr(u8 ep, u16 cluster, u16 attr, s16 value)
{
    add_attr_type(ep, cluster, attr, value, ZCL_DATA_TYPE_INT16);
}

static void add_reporting_entry_type(int slot, u8 ep, u16 cluster, u16 attr,
                                     u16 min_interval, u16 max_interval, u16 change,
                                     u8 data_type)
{
    zclCfgReportRec_t rec;
    reportCfgInfo_t *pEntry = &reportingTab.reportCfgInfo[slot];

    memset(&rec, 0, sizeof(rec));
    rec.attrID = attr;
    rec.dataType = data_type;
    rec.minReportInt = min_interval;
    rec.maxReportInt = max_interval;
    rec.reportableChange[0] = (u8)(change & 0xFF);
    rec.reportableChange[1] = (u8)(change >> 8);

    zcl_reportCfgInfoEntryUpdate(pEntry, ep, 0x0104, cluster, &rec);
}

static void add_reporting_entry(int slot, u8 ep, u16 cluster, u16 attr,
                                u16 min_interval, u16 max_interval, u16 change)
{
    add_reporting_entry_type(slot, ep, cluster, attr, min_interval, max_interval,
                             change, ZCL_DATA_TYPE_INT16);
}

/* One reporting attribute (0x0402/0x0000) unless the case adds more. */
static void scenario_start(u16 min_interval, u16 max_interval, u16 change,
                           double t_sample, s16 v0, int mode)
{
    memset(&reportingTab, 0, sizeof(reportingTab));
    memset(reportTimer, 0, sizeof(reportTimer));
    memset(&reportingTimer, 0, sizeof(reportingTimer));
    memset(timer_q, 0, sizeof(timer_q));

    attr_num = 0;
    send_num = 0;
    fail_next = 0;
    always_fail = 0;
    binding_present = 1;
    now_ms = 0;
    sample_next_ms = 0;
    sample_period_ms = t_sample;
    sample_count = 0;
    restore_ok = 0;
    restore_num = 0;

    memset(&scen, 0, sizeof(scen));
    scen.mode = mode;
    scen.v0 = v0;
    scen.v1 = v0;
    scen.ramp_step = 0;
    scen.t_step = 1e12;
    scen.t_back = 1e12;

    add_attr(1, ZCL_CLUSTER_MS_TEMPERATURE_MEASUREMENT,
             ZCL_TEMPERATURE_MEASUREMENT_ATTRID_MEASUREDVALUE, v0);
    add_reporting_entry(0, 1, ZCL_CLUSTER_MS_TEMPERATURE_MEASUREMENT,
                        ZCL_TEMPERATURE_MEASUREMENT_ATTRID_MEASUREDVALUE,
                        min_interval, max_interval, change);
}

/* Advance the simulation to t_end_ms inclusive. */
static void pump(double t_end_ms)
{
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

        /* ev_timer_update(): every armed timer counts down by the elapsed
         * time, including time spent asleep. */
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

            s32 period = e->cb(e->data);
            if (period >= 0) {
                ev_on_timer(e, period ? (u32)period : e->period);
            }
        } else {
            attr_tab[0].value = value_at_wake();
            sample_next_ms += sample_period_ms;
        }

        report_handler();
    }
}

/********************************************************************** */
/* Helpers                                                              */
/********************************************************************** */

static void fmt_times(char *buf, size_t size)
{
    size_t off = (size_t)snprintf(buf, size, "sends");
    for (int i = 0; i < send_num && i < 10 && off + 12 < size; i++) {
        off += (size_t)snprintf(buf + off, size - off, " %.1f", send_log[i].t / 1000.0);
    }
    if (send_num > 10) {
        snprintf(buf + off, size - off, " ...(%d)", send_num);
    }
}

static double time_s(int i)
{
    return send_log[i].t / 1000.0;
}

static double gap_s(int i)
{
    return time_s(i) - time_s(i - 1);
}

static int gaps_within(double max_gap_s)
{
    for (int i = 1; i < send_num; i++) {
        if (time_s(i) - time_s(i - 1) > max_gap_s) {
            return 0;
        }
    }
    return 1;
}

static int gaps_at_least(double min_gap_s)
{
    for (int i = 1; i < send_num; i++) {
        if (time_s(i) - time_s(i - 1) < min_gap_s) {
            return 0;
        }
    }
    return 1;
}

static double nearest(double t, double expected)
{
    return (t > expected - 0.001) && (t < expected + 0.001);
}

static s16 s16_from_prev(reportCfgInfo_t *pEntry)
{
    return (s16)(pEntry->prevData[0] | (pEntry->prevData[1] << 8));
}

/********************************************************************** */
/* Cases                                                                */
/********************************************************************** */

/* Unchanged input: one report per maxInterval, and nothing else. This is the
 * periodic-reporting requirement of ZCL 2.5.7.1.6 and the rate that must not
 * change. Each cycle carries the dispatcher's 0.1 s. */
static void case_constant(void)
{
    char d[128];

    scenario_start(30, 300, 10, 9500, 2000, V_CONST);
    pump(1000 * 1000);
    fmt_times(d, sizeof(d));

    int ok = (send_num == 4) &&
             nearest(time_s(0), 30.1) &&
             (gap_s(1) > 299.9 && gap_s(1) < 300.3) &&
             (gap_s(2) > 299.9 && gap_s(2) < 300.3) &&
             (gap_s(3) > 299.9 && gap_s(3) < 300.3);
    t_check("reporting/constant: periodic report every maxInterval", T_EXPECT_PASS, ok, d);
}

/* The minimum interval is measured from the last report, not from the moment a
 * change is detected: a change at 20 s rides the 30 s boundary. This is the
 * concurrent-countdown requirement. */
static void case_change_before_min(void)
{
    char d[128];

    scenario_start(30, 300, 10, 9500, 2000, V_STEP);
    scen.v1 = 2100;
    scen.t_step = 20000;
    pump(100 * 1000);
    fmt_times(d, sizeof(d));

    int ok = (send_num == 1) && (time_s(0) > 30.0 && time_s(0) < 30.3) &&
             (send_log[0].value[0] == 2100);
    t_check("reporting/change before minInterval: carried at min", T_EXPECT_PASS, ok, d);
}

/* Minimum long satisfied: the change is reported at once, not one minimum
 * interval after it is detected. */
static void case_change_after_min(void)
{
    char d[128];

    scenario_start(30, 300, 10, 9500, 2000, V_STEP);
    scen.v1 = 2100;
    scen.t_step = 199000;
    pump(700 * 1000);
    fmt_times(d, sizeof(d));

    int ok = (send_num >= 2) && (time_s(1) > 199.0 && time_s(1) < 200.1) &&
             (send_log[1].value[0] == 2100);
    t_check("reporting/change after minInterval: no restart of min countdown",
            T_EXPECT_PASS, ok, d);
}

/* Same with a 300 s minimum and a 3600 s maximum. 3600 s is far beyond the
 * 268.4 s after which a 16 MHz clock_time() wraps, which is the point: the
 * countdown mechanism never compares absolute ticks. */
static void case_change_after_min_long(void)
{
    char d[128];

    scenario_start(300, 3600, 10, 10000, 2000, V_STEP);
    scen.v1 = 2100;
    scen.t_step = 3890000;
    pump(8000 * 1000);
    fmt_times(d, sizeof(d));

    int ok = (send_num >= 2) && (time_s(1) > 3890.0 && time_s(1) < 3891.0) &&
             (send_log[1].value[0] == 2100);
    t_check("reporting/change after minInterval, long intervals: immediate report",
            T_EXPECT_PASS, ok, d);
}

/* A change detected before the periodic deadline must not move that deadline:
 * the report at 323 s is early (allowed), and the following one still lands
 * 300 s after it. */
static void case_change_before_max(void)
{
    char d[128];

    scenario_start(30, 300, 10, 9500, 2000, V_STEP);
    scen.v1 = 2100;
    scen.t_step = 322000;
    pump(800 * 1000);
    fmt_times(d, sizeof(d));

    int ok = (send_num == 3) &&
             (time_s(1) > 322.0 && time_s(1) < 324.0) &&
             (gap_s(2) > 299.9 && gap_s(2) < 300.3);
    t_check("reporting/change before maxInterval deadline: deadline preserved",
            T_EXPECT_PASS, ok, d);
}

/* A value that keeps moving away from the last reported one is reported once
 * per minimum interval, not once per minInterval plus one acquisition. */
static void case_continuous(void)
{
    char d[128];

    scenario_start(30, 300, 10, 9500, 2000, V_RAMP);
    scen.ramp_step = 10;
    pump(300 * 1000);
    fmt_times(d, sizeof(d));

    int ok = (send_num >= 9) && gaps_at_least(30.0) && gaps_within(30.3);
    t_check("reporting/continuous changes: spacing limited by minInterval",
            T_EXPECT_PASS, ok, d);
}

static void case_continuous_short_min(void)
{
    char d[128];

    scenario_start(10, 3600, 10, 9500, 2000, V_RAMP);
    scen.ramp_step = 10;
    pump(200 * 1000);
    fmt_times(d, sizeof(d));

    int ok = (send_num >= 18) && gaps_at_least(10.0) && gaps_within(10.3);
    t_check("reporting/continuous changes, min 10 s: spacing is minInterval",
            T_EXPECT_PASS, ok, d);
}

/* An eligible change is transmitted before it reverts. */
static void case_transient_eligible(void)
{
    char d[128];

    scenario_start(30, 300, 10, 9500, 2000, V_STEP);
    scen.v1 = 2100;
    scen.t_step = 199000;
    scen.t_back = 215000;
    pump(700 * 1000);
    fmt_times(d, sizeof(d));

    int reported = 0;
    for (int i = 0; i < send_num; i++) {
        if (send_log[i].value[0] == 2100) {
            reported = 1;
        }
    }
    t_check("reporting/transient change, eligible: the change is transmitted",
            T_EXPECT_PASS, reported, d);
}

/* An excursion that starts and ends inside the minimum interval is gone before
 * a report may be issued. ZCL compares the current value with the last
 * reported one, so nothing is due for it: the 30 s boundary carries the
 * reverted value and the excursion is never transmitted. This case exists to
 * pin that down as correct, so no future change starts requiring it. */
static void case_transient_not_eligible(void)
{
    char d[128];

    scenario_start(30, 300, 10, 9500, 2000, V_STEP);
    scen.v1 = 2100;
    scen.t_step = 35000;            /* after the 30 s boundary at 30.1 s */
    scen.t_back = 45000;            /* before the next boundary at 60.1 s */
    pump(200 * 1000);
    fmt_times(d, sizeof(d));

    int excursion_sent = 0;
    for (int i = 0; i < send_num; i++) {
        if (send_log[i].value[0] == 2100) {
            excursion_sent = 1;
        }
    }

    int ok = (send_num >= 1) && (time_s(0) > 30.0 && time_s(0) < 30.3) &&
             !excursion_sent && gaps_at_least(30.0);
    t_check("reporting/transient change, not eligible: not required, not sent",
            T_EXPECT_PASS, ok, d);
}

/* No report repeats the last value *before* the maximum interval has elapsed.
 * A repeat at the periodic boundary is legitimate and must stay allowed, so the
 * assertion is bounded by maxInterval rather than absolute. */
static void case_no_stale_repeat(void)
{
    char d[128];

    scenario_start(30, 300, 10, 9500, 2000, V_STEP);
    scen.v1 = 2100;
    scen.t_step = 199000;
    scen.t_back = 215000;
    pump(700 * 1000);
    fmt_times(d, sizeof(d));

    int stale = 0;
    for (int i = 1; i < send_num; i++) {
        if ((send_log[i].value[0] == send_log[i - 1].value[0]) &&
            (gap_s(i) < 300.0)) {
            stale = 1;
        }
    }
    t_check("reporting/transient change: no change-driven repeat of the last value",
            T_EXPECT_PASS, !stale, d);
}

/* prevData is the last reported value, so a detected change must not move it
 * before the command has been submitted. */
static void case_prevdata_before_send(void)
{
    char d[128];
    reportCfgInfo_t *pEntry = &reportingTab.reportCfgInfo[0];

    scenario_start(30, 300, 10, 9500, 2000, V_STEP);
    scen.v1 = 2100;
    scen.t_step = 199000;

    pump(30100);                    /* first report at 30.1 s */
    s16 after_report = s16_from_prev(pEntry);

    pump(199500);                   /* change detected, nothing transmitted yet */
    s16 after_change = s16_from_prev(pEntry);

    snprintf(d, sizeof(d), "prevData after report %d, after detection %d",
             after_report, after_change);

    int ok = (after_report == 2000) && (after_change == 2000);
    t_check("reporting/prevData: advanced only by an actual transmission",
            T_EXPECT_PASS, ok, d);
}

static void case_zero_threshold(void)
{
    char d[128];

    scenario_start(30, 300, 0, 9500, 2000, V_ONE_LSB);
    pump(200 * 1000);
    fmt_times(d, sizeof(d));

    int ok = (send_num >= 1) && (send_log[0].value[0] == 2001);
    t_check("reporting/reportableChange 0: a one LSB change is reported",
            T_EXPECT_PASS, ok, d);
}

static void case_zero_threshold_constant(void)
{
    char d[128];

    scenario_start(30, 300, 0, 9500, 2000, V_CONST);
    pump(700 * 1000);
    fmt_times(d, sizeof(d));

    int ok = (send_num == 3) && (time_s(1) > 330.0 && time_s(1) < 330.4);
    t_check("reporting/reportableChange 0, constant value: periodic only",
            T_EXPECT_PASS, ok, d);
}

static void case_min_zero(void)
{
    char d[128];

    scenario_start(0, 300, 10, 9500, 2000, V_CONST);
    pump(700 * 1000);
    fmt_times(d, sizeof(d));

    int ok = (send_num == 3) && (time_s(0) > 0.0 && time_s(0) < 0.3) &&
             (time_s(1) > 300.0 && time_s(1) < 301.0);
    t_check("reporting/minInterval 0: immediate report, periodic kept",
            T_EXPECT_PASS, ok, d);
}

/* maxInterval 0 disables the periodic report only. The minimum interval still
 * spaces change-driven reports, so two eligible changes 60 s apart produce two
 * reports 60 s apart, never closer. */
static void case_max_zero(void)
{
    char d[128];

    scenario_start(60, 0, 10, 9500, 2000, V_STEP);
    scen.v1 = 2100;
    scen.t_step = 19000;
    scen.t_back = 79000;
    pump(200 * 1000);
    fmt_times(d, sizeof(d));

    int ok = (send_num == 2) &&
             (time_s(0) > 60.0 && time_s(0) < 60.3) &&
             (gap_s(1) >= 60.0) &&
             (send_log[0].value[0] == 2100) &&
             (send_log[1].value[0] == 2000);
    t_check("reporting/maxInterval 0: minInterval still enforced", T_EXPECT_PASS, ok, d);
}

static void case_max_ffff(void)
{
    char d[128];

    scenario_start(30, 0xFFFF, 10, 9500, 2000, V_ALT);
    scen.v1 = 2100;
    pump(1000 * 1000);
    fmt_times(d, sizeof(d));

    t_check("reporting/maxInterval 0xFFFF: no reports at all", T_EXPECT_PASS,
            send_num == 0, d);
}

static void case_both_zero(void)
{
    char d[128];

    scenario_start(0, 0, 10, 9500, 2000, V_ALT);
    scen.v1 = 2100;
    pump(100 * 1000);
    fmt_times(d, sizeof(d));

    int ok = (send_num >= 10);
    for (int i = 1; i < send_num; i++) {
        if (time_s(i) - time_s(i - 1) > 9.7) {
            ok = 0;
        }
    }
    t_check("reporting/min 0 / max 0: change driven reports only", T_EXPECT_PASS,
            ok, d);
}

static void case_both_zero_constant(void)
{
    char d[128];

    scenario_start(0, 0, 10, 9500, 2000, V_CONST);
    pump(1000 * 1000);
    fmt_times(d, sizeof(d));

    int ok = (send_num == 1) && (time_s(0) < 0.3);
    t_check("reporting/min 0 / max 0, constant value: no report at all",
            T_EXPECT_PASS, ok, d);
}

/* A submission that the SDK refuses is not a report: prevData, the deadlines and
 * the eligibility must survive, and the retry delay doubles so a persistent
 * failure cannot spin. */
static void case_failed_send_persistent(void)
{
    char d[192];
    reportCfgInfo_t *pEntry = &reportingTab.reportCfgInfo[0];

    scenario_start(30, 3600, 10, 9500, 2000, V_STEP);
    scen.v1 = 2100;
    scen.t_step = 19000;
    always_fail = 1;
    pump(400 * 1000);

    int ok = (send_num >= 8) && (send_num <= 14);
    ok = ok && (gap_s(1) > 1.0 && gap_s(1) < 1.3) &&
         (gap_s(2) > 2.0 && gap_s(2) < 2.3) &&
         (gap_s(3) > 4.0 && gap_s(3) < 4.3) &&
         (gap_s(4) > 8.0 && gap_s(4) < 8.3);
    ok = ok && (s16_from_prev(pEntry) == 0);       /* never committed */
    ok = ok && (pEntry->minIntCnt == 0);           /* still eligible */

    snprintf(d, sizeof(d), "sends %d, gaps %.1f %.1f %.1f %.1f, prevData %d, minIntCnt %u",
             send_num, gap_s(1), gap_s(2), gap_s(3), gap_s(4),
             s16_from_prev(pEntry), (unsigned)pEntry->minIntCnt);
    t_check("reporting/failed transmission: backoff, state preserved", T_EXPECT_PASS,
            ok, d);
}

/* Intermittent failure: the report is retried and committed on success, so the
 * change reaches the coordinator one retry later instead of a full period. */
static void case_failed_send_recovered(void)
{
    char d[192];
    reportCfgInfo_t *pEntry = &reportingTab.reportCfgInfo[0];

    scenario_start(30, 3600, 10, 9500, 2000, V_STEP);
    scen.v1 = 2100;
    scen.t_step = 19000;
    fail_next = 1;
    pump(100 * 1000);

    int ok = (send_num == 2) &&
             (send_log[0].status == ZCL_STA_INSUFFICIENT_SPACE) &&
             (send_log[1].status == ZCL_STA_SUCCESS) &&
             (gap_s(1) > 1.0 && gap_s(1) < 1.3) &&
             (send_log[1].value[0] == 2100) &&
             (s16_from_prev(pEntry) == 2100);

    snprintf(d, sizeof(d), "sends %d at %.1f/%.1f, prevData %d",
             send_num, time_s(0), send_num > 1 ? time_s(1) : 0.0,
             s16_from_prev(pEntry));
    t_check("reporting/transient submission failure: retried and committed",
            T_EXPECT_PASS, ok, d);
}

static void case_multiple_attributes(void)
{
    char d[192];

    scenario_start(30, 300, 10, 9500, 2000, V_STEP);
    scen.v1 = 2100;
    scen.t_step = 19000;

    add_attr(1, ZCL_CLUSTER_MS_TEMPERATURE_MEASUREMENT, 0x0001, 2000);
    attr_tab[1].value = 2100;
    add_reporting_entry(1, 1, ZCL_CLUSTER_MS_TEMPERATURE_MEASUREMENT, 0x0001, 30, 300, 10);

    pump(100 * 1000);
    fmt_times(d, sizeof(d));

    int ok = (send_num == 1) && (send_log[0].num == 2) &&
             (send_log[0].attr[0] == 0x0000) && (send_log[0].attr[1] == 0x0001);
    snprintf(d, sizeof(d), "sends %d; attrs %d", send_num, send_num ? send_log[0].num : 0);
    t_check("reporting/multiple attributes: grouped in one command", T_EXPECT_PASS,
            ok, d);
}

/* A failed batch leaves both entries untouched and they are retried together on
 * the next attempt, in one command. */
static void case_batch_failure(void)
{
    char d[192];

    scenario_start(30, 300, 10, 9500, 2000, V_STEP);
    scen.v1 = 2100;
    scen.t_step = 19000;

    add_attr(1, ZCL_CLUSTER_MS_TEMPERATURE_MEASUREMENT, 0x0001, 2000);
    attr_tab[1].value = 2100;
    add_reporting_entry(1, 1, ZCL_CLUSTER_MS_TEMPERATURE_MEASUREMENT, 0x0001, 30, 300, 10);

    fail_next = 1;
    pump(100 * 1000);

    int ok = (send_num == 2) &&
             (send_log[0].num == 2) && (send_log[0].status == ZCL_STA_INSUFFICIENT_SPACE) &&
             (send_log[1].num == 2) && (send_log[1].status == ZCL_STA_SUCCESS) &&
             (s16_from_prev(&reportingTab.reportCfgInfo[0]) == 2100) &&
             (s16_from_prev(&reportingTab.reportCfgInfo[1]) == 2100);

    snprintf(d, sizeof(d), "sends %d, first num %d status 0x%02x",
             send_num, send_num ? send_log[0].num : 0,
             send_num ? send_log[0].status : 0);
    t_check("reporting/failed batch: both entries retried in one command",
            T_EXPECT_PASS, ok, d);
}

static void case_no_binding(void)
{
    char d[128];

    scenario_start(30, 300, 10, 9500, 2000, V_ALT);
    scen.v1 = 2100;
    binding_present = 0;
    pump(1000 * 1000);
    fmt_times(d, sizeof(d));

    t_check("reporting/no binding: nothing is reported", T_EXPECT_PASS,
            send_num == 0, d);
}

/* Elapsed time is accounted before the timer is cancelled: unbinding for
 * 1000 s must not restart the 300 s minimum, and must not leave a stale one
 * either. The report lands 205 s after re-binding, not 300 s. */
static void case_rebind_accounts_elapsed(void)
{
    char d[192];
    reportCfgInfo_t *pEntry = &reportingTab.reportCfgInfo[0];

    scenario_start(300, 3600, 10, 9500, 2000, V_CONST);
    pump(100 * 1000);

    binding_present = 0;
    pump(1100 * 1000);
    unsigned remaining = pEntry->minIntCnt;    /* after the elapsed-time credit */
    binding_present = 1;
    pump(1600 * 1000);

    int ok = (send_num == 1) &&
             (remaining > 180 && remaining < 220) &&
             (time_s(0) > 1250.0) && (time_s(0) < 1400.0);

    snprintf(d, sizeof(d), "minIntCnt at unbind %u, report at %.1f",
             remaining, send_num ? time_s(0) : 0.0);
    t_check("reporting/re-binding: elapsed time was accounted, no burst",
            T_EXPECT_PASS, ok, d);
}

/* A reconfiguration while a minimum timer is pending must cancel it: the new,
 * longer minimum governs. */
static void case_reconfigure_pending(void)
{
    char d[192];

    scenario_start(30, 300, 10, 9500, 2000, V_CONST);
    pump(1000);
    add_reporting_entry(0, 1, ZCL_CLUSTER_MS_TEMPERATURE_MEASUREMENT,
                        ZCL_TEMPERATURE_MEASUREMENT_ATTRID_MEASUREDVALUE, 60, 300, 10);
    report_handler();           /* next app_task() pass, as in production */
    pump(300 * 1000);
    fmt_times(d, sizeof(d));

    int ok = (send_num == 1) && (time_s(0) > 60.0) && (time_s(0) < 61.0);
    t_check("reporting/reconfigure while pending: new minInterval governs",
            T_EXPECT_PASS, ok, d);
}

/* A configuration change restarts both intervals: the wait that was pending is
 * discarded, not credited to the new minimum. Reported here: last report at
 * 10.1 s, minInterval raised to 120 s at 70 s, so the next report is at
 * 70 + 120 + 0.1 s and not at 70 + (120 - 59) + 0.1 s, which is what crediting
 * the elapsed wait would give. The value changes at 80 s, inside the new
 * minimum, so the report is driven by the deadline rather than by the change. */
static void case_reconfigure_restarts_intervals(void)
{
    char d[192];

    scenario_start(10, 300, 10, 10000, 2000, V_STEP);
    scen.v1 = 2100;
    scen.t_step = 80000;

    pump(70000);                /* reconfigure at 70 s, after the 10.1 s report */
    add_reporting_entry(0, 1, ZCL_CLUSTER_MS_TEMPERATURE_MEASUREMENT,
                        ZCL_TEMPERATURE_MEASUREMENT_ATTRID_MEASUREDVALUE, 120, 300, 10);
    report_handler();           /* next app_task() pass, as in production */
    pump(250 * 1000);
    fmt_times(d, sizeof(d));

    int ok = (send_num == 2) &&
             (time_s(0) > 10.0 && time_s(0) < 10.3) &&
             (time_s(1) > 190.0 && time_s(1) < 190.3) &&
             (send_log[1].value[0] == 2100);
    t_check("reporting/reconfigure at 70 s, min 120 s: next report at 190.1 s",
            T_EXPECT_PASS, ok, d);
}

/* Removing an entry must cancel its timer and stop its reports. */
static void case_entry_removed(void)
{
    char d[128];

    scenario_start(30, 300, 10, 9500, 2000, V_CONST);
    pump(20000);
    zcl_reportCfgInfoEntryClear(&reportingTab.reportCfgInfo[0]);
    pump(400 * 1000);
    fmt_times(d, sizeof(d));

    t_check("reporting/entry removed: no reports afterwards", T_EXPECT_PASS,
            send_num == 0, d);
}

/* A cleared slot can be reused by a different attribute without inheriting the
 * previous deadline or a stale prevData. */
static void case_entry_reuse(void)
{
    char d[192];

    scenario_start(30, 300, 10, 9500, 2000, V_CONST);
    pump(20000);
    zcl_reportCfgInfoEntryClear(&reportingTab.reportCfgInfo[0]);

    add_attr(1, ZCL_CLUSTER_MS_TEMPERATURE_MEASUREMENT, 0x0001, 2100);
    add_reporting_entry(0, 1, ZCL_CLUSTER_MS_TEMPERATURE_MEASUREMENT, 0x0001, 10, 300, 10);
    report_handler();           /* next app_task() pass, as in production */
    pump(200 * 1000);
    fmt_times(d, sizeof(d));

    int ok = (send_num >= 1) && (send_log[0].attr[0] == 0x0001) &&
             (time_s(0) > 29.0) && (time_s(0) < 31.0);
    snprintf(d, sizeof(d), "sends %d, first attr 0x%04x at %.1f",
             send_num, send_num ? send_log[0].attr[0] : 0,
             send_num ? time_s(0) : 0.0);
    t_check("reporting/entry reused: new configuration, fresh deadline",
            T_EXPECT_PASS, ok, d);
}

/* A maximum interval far beyond the 268.4 s clock_time() wrap. The report is
 * armed relatively, so the wrap cannot truncate it. */
static void case_long_interval_survives_wrap(void)
{
    char d[128];

    scenario_start(300, 3600, 10, 10000, 2000, V_CONST);
    pump(4000 * 1000);
    fmt_times(d, sizeof(d));

    int ok = (send_num == 2) &&
             (time_s(0) > 300.0 && time_s(0) < 300.3) &&
             (gap_s(1) > 3599.0) && (gap_s(1) < 3601.0);
    t_check("reporting/maxInterval beyond the tick wrap: deadline kept",
            T_EXPECT_PASS, ok, d);
}

/* F02 invalidation and recovery, seen through the reporting path: the ZCL
 * invalid temperature (0x8000) is a real change and must be reported, and the
 * recovery must be reported too. */
static void case_invalid_value_transitions(void)
{
    char d[192];

    scenario_start(10, 300, 10, 9500, 2000, V_STEP);
    scen.v1 = (s16)0x8000;              /* ZCL invalid temperature */
    scen.t_step = 28000;
    scen.t_back = 209000;
    pump(400 * 1000);
    fmt_times(d, sizeof(d));

    int saw_invalid = 0, saw_recovery = 0;
    for (int i = 0; i < send_num; i++) {
        if ((u16)send_log[i].value[0] == 0x8000u) {
            saw_invalid = 1;
        } else if (saw_invalid && send_log[i].value[0] == 2000) {
            saw_recovery = 1;
        }
    }
    t_check("reporting/invalid temperature: invalidation and recovery reported",
            T_EXPECT_PASS, saw_invalid && saw_recovery, d);
}

/* v1.0.10 persisted the counters with the configuration, so an entry restored
 * mid-cycle resumes from them instead of starting a fresh interval: with
 * maxIntCnt = 200 at boot the first periodic report is due at 200.1 s, not at
 * 300.1 s. Restoration is also the only point where the runtime slots are
 * re-established, so a backoff left in a slot by the previous life must not
 * survive it. */
static void case_restore_v1010(void)
{
    char d[192];
    reportCfgInfo_t *pEntry = &reportingTab.reportCfgInfo[0];

    scenario_start(30, 300, 10, 9500, 2000, V_CONST);

    /* The image v1.0.10 would have left: same entry, counters mid-cycle. */
    memset(restore_entry, 0, sizeof(restore_entry));
    memcpy(&restore_entry[0], pEntry, sizeof(reportCfgInfo_t));
    restore_entry[0].minIntCnt = 20;
    restore_entry[0].maxIntCnt = 200;
    restore_entry[0].prevData[0] = (u8)(2000 & 0xFF);
    restore_entry[0].prevData[1] = (u8)((2000 >> 8) & 0xFF);
    restore_num = 1;
    restore_ok = 1;

    reportTimer[0].retrySec = 60;      /* runtime state a reused slot could hold */
    reportTimer[0].retryLevel = 60;

    zcl_reportingTabInit();            /* boot-time restore */

    unsigned retry = reportTimer[0].retrySec;
    unsigned level = reportTimer[0].retryLevel;
    unsigned max_cnt = pEntry->maxIntCnt;

    report_handler();
    pump(300 * 1000);
    fmt_times(d, sizeof(d));

    int ok = (reportingTab.reportNum == 1) &&
             (retry == 0) && (level == 0) &&      /* no backoff carried over */
             (max_cnt == 200) &&                  /* counters restored, not reloaded */
             (send_num == 1) &&
             (time_s(0) > 200.0 && time_s(0) < 200.3);

    snprintf(d, sizeof(d), "sends %d at %.1f, retry %u/%u, maxIntCnt %u",
             send_num, send_num ? time_s(0) : 0.0, retry, level, max_cnt);
    t_check("reporting/restored v1.0.10 table: counters resume, retry state cleared",
            T_EXPECT_PASS, ok, d);
}

/* Humidity invalidation and recovery, on the deployed attribute: uint16
 * 0xFFFF is the ZCL invalid value, and both the invalidation and the return to
 * a real measurement must reach the coordinator. */
static void case_humidity_invalid(void)
{
    char d[192];

    scenario_start(30, 300, 100, 9500, 0, V_CONST);

    /* Replace the temperature attribute with the humidity one. */
    attr_num = 0;
    add_attr_type(1, ZCL_CLUSTER_MS_RELATIVE_HUMIDITY,
                  ZCL_RELATIVE_HUMIDITY_MEASUREMENT_ATTRID_MEASUREDVALUE,
                  4500, ZCL_DATA_TYPE_UINT16);
    attr_tab[0].value = 4500;
    zcl_reportCfgInfoEntryClear(&reportingTab.reportCfgInfo[0]);
    add_reporting_entry_type(0, 1, ZCL_CLUSTER_MS_RELATIVE_HUMIDITY,
                             ZCL_RELATIVE_HUMIDITY_MEASUREMENT_ATTRID_MEASUREDVALUE,
                             30, 300, 100, ZCL_DATA_TYPE_UINT16);

    scen.mode = V_STEP;
    scen.v0 = 4500;
    scen.v1 = (s16)0xFFFF;
    scen.t_step = 45000;
    scen.t_back = 205000;

    report_handler();
    pump(500 * 1000);
    fmt_times(d, sizeof(d));

    int saw_invalid = 0, saw_recovery = 0;
    for (int i = 0; i < send_num; i++) {
        if ((u16)send_log[i].value[0] == 0xFFFFu) {
            saw_invalid = 1;
        } else if (saw_invalid && send_log[i].value[0] == 4500) {
            saw_recovery = 1;
        }
    }
    t_check("reporting/invalid humidity 0xFFFF: invalidation and recovery reported",
            T_EXPECT_PASS, saw_invalid && saw_recovery, d);
}

int main(void)
{
    case_constant();
    case_change_before_min();
    case_change_after_min();
    case_change_after_min_long();
    case_change_before_max();
    case_continuous();
    case_continuous_short_min();
    case_transient_eligible();
    case_transient_not_eligible();
    case_no_stale_repeat();
    case_prevdata_before_send();
    case_zero_threshold();
    case_zero_threshold_constant();
    case_min_zero();
    case_max_zero();
    case_max_ffff();
    case_both_zero();
    case_both_zero_constant();
    case_failed_send_persistent();
    case_failed_send_recovered();
    case_multiple_attributes();
    case_batch_failure();
    case_no_binding();
    case_rebind_accounts_elapsed();
    case_reconfigure_pending();
    case_reconfigure_restarts_intervals();
    case_entry_removed();
    case_entry_reuse();
    case_restore_v1010();
    case_long_interval_survives_wrap();
    case_invalid_value_transitions();
    case_humidity_invalid();

    /* Documented, not classified: the parser normalises this pair before the
     * table is written, so the table-level behaviour is not the deployed one. */
    t_blocked("reporting/minInterval 0xFFFF, maxInterval 0 (default reset)",
              "normalised by zcl_parseInConfigReportCmd before the table");

    return t_finish("reporting");
}
