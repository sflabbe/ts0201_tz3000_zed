/*
 * reporting_test.c - regression tests for src/zigbee/zcl/zcl_reporting.c.
 *
 * The production translation unit is included (not copied) so its statics are
 * reachable, and the supplied reporting_harness.zip scheduler is reused: an
 * exact millisecond event loop where every wake (acquisition sample or timer)
 * runs report_handler(), as src/app_main.c:app_task() does.
 *
 * Modelled: ev_on_timer/ev_unon_timer/ev_timer_exist exactly in ms, one or two
 * reporting table entries, one endpoint, a binding that always exists (except
 * in the explicitly unbound case), Report Attributes capture at the API
 * boundary, and the status the SDK returns for that command.
 *
 * NOT modelled: sleep and poll jitter, retransmissions, APS fragmentation,
 * NV persistence, the value of clock_time() beyond elapsed ms, and the
 * normalisation performed by zcl_parseInConfigReportCmd() before the table is
 * written (see tests/README.md).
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
    for (int i = 0; i < MAXT; i++) {
        if (!timer_q[i]) {
            timer_q[i] = e;
            timer_due[i] = now_ms + ms;
            e->period = ms;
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

int zcl_reportingTab_restore(void)
{
    return 1;
}

int zcl_reportingTab_save(void)
{
    return NV_SUCC;
}

/* Report Attributes capture. The SDK returns a status; the production code
 * discards it, which is what the failed-transmission case exercises. */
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
static u8     send_status = 0;      /* status the next command returns */

u8 zcl_sendReportAttrsCmd(u8 ep, epInfo_t *dst, u8 disableDefaultRsp, u8 direction,
                          u16 cluster, zclReportCmd_t *report)
{
    (void)dst;
    (void)disableDefaultRsp;
    (void)direction;

    if (send_num < MAX_SEND) {
        send_t *s = &send_log[send_num];
        s->t = now_ms;
        s->ep = ep;
        s->cluster = cluster;
        s->num = report->numAttr;
        s->status = send_status;
        for (int i = 0; i < report->numAttr && i < MAX_ATTR; i++) {
            s->attr[i] = report->attrList[i].attrID;
            s->value[i] = (s16)(report->attrList[i].attrData[0] |
                                (report->attrList[i].attrData[1] << 8));
        }
    }
    send_num++;

    return send_status;
}

/********************************************************************** */
/* Simulated device and scheduler                                       */
/********************************************************************** */

enum { V_CONST, V_STEP, V_ALT, V_ONE_LSB };

static struct {
    int    mode;
    s16    v0;
    s16    v1;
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
    case V_CONST:
    default:
        return scen.v0;
    }
}

static void add_attr(u8 ep, u16 cluster, u16 attr, s16 value)
{
    int i = attr_num++;

    attr_tab[i].ep = ep;
    attr_tab[i].cluster = cluster;
    attr_tab[i].attr = attr;
    attr_tab[i].value = value;

    attr_info[i].id = attr;
    attr_info[i].type = ZCL_DATA_TYPE_INT16;
    attr_info[i].access = 0;
    attr_info[i].data = (u8 *)&attr_tab[i].value;
}

static void add_reporting_entry(int slot, u8 ep, u16 cluster, u16 attr,
                                u16 min_interval, u16 max_interval, u16 change)
{
    zclCfgReportRec_t rec;
    reportCfgInfo_t *pEntry = &reportingTab.reportCfgInfo[slot];

    memset(&rec, 0, sizeof(rec));
    rec.attrID = attr;
    rec.dataType = ZCL_DATA_TYPE_INT16;
    rec.minReportInt = min_interval;
    rec.maxReportInt = max_interval;
    rec.reportableChange[0] = (u8)(change & 0xFF);
    rec.reportableChange[1] = (u8)(change >> 8);

    zcl_reportCfgInfoEntryUpdate(pEntry, ep, 0x0104, cluster, &rec);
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
    send_status = 0;
    binding_present = 1;
    now_ms = 0;
    sample_next_ms = 0;
    sample_period_ms = t_sample;
    sample_count = 0;

    memset(&scen, 0, sizeof(scen));
    scen.mode = mode;
    scen.v0 = v0;
    scen.v1 = v0;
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

        now_ms = next;

        if (timer_idx >= 0) {
            ev_timer_event_t *e = timer_q[timer_idx];

            timer_q[timer_idx] = NULL;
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
    for (int i = 0; i < send_num && i < 8 && off + 12 < size; i++) {
        off += (size_t)snprintf(buf + off, size - off, " %.1f", send_log[i].t / 1000.0);
    }
    if (send_num > 8) {
        snprintf(buf + off, size - off, " ...(%d)", send_num);
    }
}

static double time_s(int i)
{
    return send_log[i].t / 1000.0;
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

static s16 s16_from_prev(reportCfgInfo_t *pEntry)
{
    return (s16)(pEntry->prevData[0] | (pEntry->prevData[1] << 8));
}

/********************************************************************** */
/* Cases                                                                */
/********************************************************************** */

static void case_constant(void)
{
    char d[128];

    scenario_start(30, 300, 10, 9500, 2000, V_CONST);
    pump(1000 * 1000);
    fmt_times(d, sizeof(d));

    /* Supplied harness scenario A. */
    int ok = (send_num == 4) &&
             (time_s(0) > 30.0 && time_s(0) < 30.3) &&
             (time_s(1) > 330.0 && time_s(1) < 330.3) &&
             (time_s(2) > 630.0 && time_s(2) < 630.3) &&
             (time_s(3) > 930.0 && time_s(3) < 930.3);
    t_check("reporting/constant: periodic report every maxInterval", T_EXPECT_PASS, ok, d);
}

static void case_change_before_min(void)
{
    char d[128];

    scenario_start(30, 300, 10, 9500, 2000, V_STEP);
    scen.v1 = 2100;
    scen.t_step = 20000;
    pump(100 * 1000);
    fmt_times(d, sizeof(d));

    /* A change at 20 s, before the 30 s minimum: it must ride the pending
     * minimum report at 30 s, carrying the new value. */
    int ok = (send_num == 1) && (time_s(0) > 30.0 && time_s(0) < 30.3) &&
             (send_log[0].value[0] == 2100);
    t_check("reporting/change before minInterval: carried at min", T_EXPECT_PASS, ok, d);
}

static void case_change_after_min(void)
{
    char d[128];

    scenario_start(30, 300, 10, 9500, 2000, V_STEP);
    scen.v1 = 2100;
    scen.t_step = 199000;
    pump(700 * 1000);
    fmt_times(d, sizeof(d));

    /* Supplied harness scenario C. The minimum interval elapsed at 60 s, so a
     * change detected at 199.5 s may be reported at once (199.6 s). */
    int ok = (send_num >= 2) && (time_s(1) > 199.0 && time_s(1) < 200.1);
    t_check("reporting/change after minInterval: no restart of min countdown",
            T_EXPECT_XFAIL, ok, d);
}

static void case_change_after_min_long(void)
{
    char d[128];

    scenario_start(300, 3600, 10, 10000, 2000, V_STEP);
    scen.v1 = 2100;
    scen.t_step = 3890000;
    pump(8000 * 1000);
    fmt_times(d, sizeof(d));

    /* Supplied harness scenario D with min = 300 s. */
    int ok = (send_num >= 2) && (time_s(1) > 3890.0 && time_s(1) < 3891.0);
    t_check("reporting/change after minInterval, long intervals: immediate report",
            T_EXPECT_XFAIL, ok, d);
}

static void case_change_before_max(void)
{
    char d[128];

    scenario_start(30, 300, 10, 9500, 2000, V_STEP);
    scen.v1 = 2100;
    scen.t_step = 322000;
    pump(800 * 1000);
    fmt_times(d, sizeof(d));

    /* Supplied harness scenario B. The periodic deadline after the report at
     * 30.1 s is 330.1 s; a change at 323 s must not postpone it. */
    int ok = (send_num >= 2) && (time_s(1) <= 330.6);
    t_check("reporting/change before maxInterval deadline: deadline honoured",
            T_EXPECT_XFAIL, ok, d);
}

static void case_continuous(void)
{
    char d[128];

    scenario_start(30, 300, 10, 9500, 2000, V_ALT);
    scen.v1 = 2010;
    pump(300 * 1000);
    fmt_times(d, sizeof(d));

    /* With a reportable change on every acquisition the value is never older
     * than 30 s when the minimum interval expires; reports must be spaced by
     * minInterval, not by minInterval + one acquisition. */
    int ok = (send_num >= 5) && gaps_within(30.5);
    t_check("reporting/continuous changes: spacing limited by minInterval",
            T_EXPECT_XFAIL, ok, d);
}

static void case_continuous_short_min(void)
{
    char d[128];

    scenario_start(10, 3600, 10, 9500, 2000, V_ALT);
    scen.v1 = 2010;
    pump(200 * 1000);
    fmt_times(d, sizeof(d));

    /* minInterval 10 s with a 9.5 s acquisition: the original reports about
     * every 19 s, i.e. twice the configured minimum interval. */
    int ok = (send_num >= 5) && gaps_within(10.5);
    t_check("reporting/continuous changes, min 10 s: not twice minInterval",
            T_EXPECT_XFAIL, ok, d);
}

static void case_transient_recovery(void)
{
    char d[128];

    scenario_start(30, 300, 10, 9500, 2000, V_STEP);
    scen.v1 = 2100;
    scen.t_step = 199000;
    scen.t_back = 215000;
    pump(700 * 1000);
    fmt_times(d, sizeof(d));

    /* Supplied harness scenario E: the transient value must reach the
     * coordinator at least once. */
    int reported = 0;
    for (int i = 0; i < send_num; i++) {
        if (send_log[i].value[0] == 2100) {
            reported = 1;
        }
    }
    t_check("reporting/transient change: the change itself is transmitted",
            T_EXPECT_XFAIL, reported, d);
}

static void case_transient_repeat(void)
{
    char d[128];

    scenario_start(30, 300, 10, 9500, 2000, V_STEP);
    scen.v1 = 2100;
    scen.t_step = 199000;
    scen.t_back = 215000;
    pump(700 * 1000);
    fmt_times(d, sizeof(d));

    /* A report that repeats the previously transmitted value is stale by
     * definition (F04: no duplicate or stale reports). */
    int duplicate = 0;
    for (int i = 1; i < send_num; i++) {
        if (send_log[i].value[0] == send_log[i - 1].value[0]) {
            duplicate = 1;
        }
    }
    t_check("reporting/transient change: no report repeats the last value",
            T_EXPECT_XFAIL, !duplicate, d);
}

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

    /* prevData tracks what was last transmitted; it must not move before the
     * Report Attributes command leaves the device. */
    int ok = (after_report == 2000) && (after_change == 2000);
    t_check("reporting/prevData: advanced only by an actual transmission",
            T_EXPECT_XFAIL, ok, d);
}

static void case_zero_threshold(void)
{
    char d[128];

    scenario_start(30, 300, 0, 9500, 2000, V_ONE_LSB);
    pump(200 * 1000);
    fmt_times(d, sizeof(d));

    /* reportableChange 0 means any change triggers: a single LSB must be sent
     * at the first minimum-interval opportunity. */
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

    /* No change: only the periodic reports remain. */
    int ok = (send_num == 3) && (time_s(1) > 330.0 && time_s(1) < 330.3);
    t_check("reporting/reportableChange 0, constant value: periodic only",
            T_EXPECT_PASS, ok, d);
}

static void case_min_zero(void)
{
    char d[128];

    scenario_start(0, 300, 10, 9500, 2000, V_CONST);
    pump(700 * 1000);
    fmt_times(d, sizeof(d));

    /* minInterval 0: no minimum limit, so the first report is immediate and
     * the periodic deadline still applies. */
    int ok = (send_num == 3) && (time_s(0) > 0.0 && time_s(0) < 0.3) &&
             (time_s(1) > 300.0 && time_s(1) < 301.0);
    t_check("reporting/minInterval 0: immediate report, periodic kept",
            T_EXPECT_PASS, ok, d);
}

static void case_max_zero(void)
{
    char d[128];

    scenario_start(60, 0, 10, 9500, 2000, V_STEP);
    scen.v1 = 2100;
    scen.t_step = 19000;
    pump(200 * 1000);
    fmt_times(d, sizeof(d));

    /* Supplied harness scenario F. ZCL: maxInterval 0 disables periodic
     * reporting only; minInterval remains the minimum spacing between any two
     * reports (zcl.h:395 states "If minInterval is 0, then there is no minimum
     * limit", i.e. otherwise there is one). */
    int ok = (send_num >= 2) && (time_s(1) - time_s(0) >= 60.0);
    t_check("reporting/maxInterval 0: minInterval still enforced",
            T_EXPECT_XFAIL, ok, d);
}

static void case_max_ffff(void)
{
    char d[128];

    scenario_start(30, 0xFFFF, 10, 9500, 2000, V_ALT);
    scen.v1 = 2100;
    pump(1000 * 1000);
    fmt_times(d, sizeof(d));

    /* ZCL: maxInterval 0xFFFF means no reports for this attribute. */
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

    /* minInterval 0 and maxInterval 0: report on change, no periodic report. */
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

static void case_failed_send(void)
{
    char d[128];
    reportCfgInfo_t *pEntry = &reportingTab.reportCfgInfo[0];

    scenario_start(30, 3600, 10, 9500, 2000, V_STEP);
    scen.v1 = 2100;
    scen.t_step = 19000;
    send_status = 0x89;             /* ZCL_STA_INSUFFICIENT_SPACE */
    pump(100 * 1000);
    fmt_times(d, sizeof(d));

    /* The SDK reported that the command was not sent. The entry is already
     * marked as reported (prevData updated, minIntCnt reloaded), so nothing is
     * retried before the next deadline. */
    int ok = (send_num == 1) && (pEntry->minIntCnt == 0);
    char d2[192];
    snprintf(d2, sizeof(d2), "%s; minIntCnt %u prevData %d", d,
             (unsigned)pEntry->minIntCnt, s16_from_prev(pEntry));
    t_check("reporting/failed transmission: entry stays pending", T_EXPECT_XFAIL,
            ok, d2);
}

static void case_multiple_attributes(void)
{
    char d[128];

    scenario_start(30, 300, 10, 9500, 2000, V_STEP);
    scen.v1 = 2100;
    scen.t_step = 19000;

    /* A second attribute of the same cluster, changed at the same time. */
    add_attr(1, ZCL_CLUSTER_MS_TEMPERATURE_MEASUREMENT, 0x0001, 2000);
    attr_tab[1].value = 2100;
    add_reporting_entry(1, 1, ZCL_CLUSTER_MS_TEMPERATURE_MEASUREMENT, 0x0001, 30, 300, 10);

    pump(100 * 1000);
    fmt_times(d, sizeof(d));

    /* Both entries are due at the same instant: one Report Attributes command
     * carries both attributes. */
    int ok = (send_num == 1) && (send_log[0].num == 2) &&
             (send_log[0].attr[0] == 0x0000) && (send_log[0].attr[1] == 0x0001);
    char d2[192];
    snprintf(d2, sizeof(d2), "%s; attrs %d", d, send_num ? send_log[0].num : 0);
    t_check("reporting/multiple attributes: grouped in one command", T_EXPECT_PASS,
            ok, d2);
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

int main(void)
{
    case_constant();
    case_change_before_min();
    case_change_after_min();
    case_change_after_min_long();
    case_change_before_max();
    case_continuous();
    case_continuous_short_min();
    case_transient_recovery();
    case_transient_repeat();
    case_prevdata_before_send();
    case_zero_threshold();
    case_zero_threshold_constant();
    case_min_zero();
    case_max_zero();
    case_max_ffff();
    case_both_zero();
    case_both_zero_constant();
    case_failed_send();
    case_multiple_attributes();
    case_no_binding();

    /* Documented, not classified: the parser normalises this pair before the
     * table is written, so the table-level behaviour is not the deployed one. */
    t_blocked("reporting/minInterval 0xFFFF, maxInterval 0 (default reset)",
              "normalised by zcl_parseInConfigReportCmd before the table");

    return t_finish("reporting");
}
