/*
 * stub.c - host stubs for the SDK, the I2C driver and the ZCL attribute layer.
 *
 * Linked by the acquisition and sensor suites. src/app_sensor.c,
 * src/sensors/cht8305.c and src/zigbee/zcl/zcl_reporting.c are compiled
 * unmodified; everything they call into the SDK arrives here.
 */
#include "stub.h"

stub_t g_stub;

config_t   config;
app_ctx_t  g_appCtx;
u8         reg_i2c_status;

zcl_temperatureAttr_t    g_zcl_temperatureAttrs;
zcl_humidityAttr_t       g_zcl_humidityAttrs;
zcl_onOffSwitchCfgAttr_t g_zcl_onOffSwitchCfgAttrs[2];

#define STUB_TIMER_POOL     4
static ev_timer_event_t  timer_pool[STUB_TIMER_POOL];
static aps_binding_entry_t bind_tbl[APS_BINDING_TABLE_NUM];

void stub_reset(void)
{
    memset(&g_stub, 0, sizeof(g_stub));
    memset(&config, 0, sizeof(config));
    memset(&g_appCtx, 0, sizeof(g_appCtx));
    memset(timer_pool, 0, sizeof(timer_pool));
    memset(bind_tbl, 0, sizeof(bind_tbl));
    reg_i2c_status = 0;

    g_stub.present   = 1;
    g_stub.raw_temp  = 0x8000;
    g_stub.raw_hum   = 0x8000;
    g_stub.send_status = 0;     /* ZCL_STA_SUCCESS */
    g_stub.binding = 1;
    g_stub.adc_mv  = 3300;      /* a healthy supply: above every gate level */

    /* Power-on attribute values, as in src/app_endpoint_cfg.c:249-307 and
     * src/zigbee/zcl/zcl_onoffSwitchCfg.c. */
    memset(&g_zcl_temperatureAttrs, 0, sizeof(g_zcl_temperatureAttrs));
    g_zcl_temperatureAttrs.value = 0x8000;
    g_zcl_temperatureAttrs.minValue = -4000;
    g_zcl_temperatureAttrs.maxValue = 12500;
    g_zcl_temperatureAttrs.temperature_onoff = DEFAULT_TEMPERATURE_ONOFF;
    g_zcl_temperatureAttrs.temperature_onoff_low = DEFAULT_TEMPERATURE_ONOFF_MIN;
    g_zcl_temperatureAttrs.temperature_onoff_high = DEFAULT_TEMPERATURE_ONOFF_MAX;

    memset(&g_zcl_humidityAttrs, 0, sizeof(g_zcl_humidityAttrs));
    g_zcl_humidityAttrs.value = 0xFFFF;
    g_zcl_humidityAttrs.maxValue = 10000;
    g_zcl_humidityAttrs.humidity_onoff = DEFAULT_HUMIDITY_ONOFF;
    g_zcl_humidityAttrs.humidity_onoff_low = DEFAULT_HUMIDITY_ONOFF_MIN;
    g_zcl_humidityAttrs.humidity_onoff_high = DEFAULT_HUMIDITY_ONOFF_MAX;

    memset(g_zcl_onOffSwitchCfgAttrs, 0, sizeof(g_zcl_onOffSwitchCfgAttrs));
    g_zcl_onOffSwitchCfgAttrs[0].switchActions = ZCL_SWITCH_ACTION_ON_OFF;
    g_zcl_onOffSwitchCfgAttrs[1].switchActions = ZCL_SWITCH_ACTION_ON_OFF;
}

/* ---------------------------------------------------------------- timers */
u32 clock_time(void)
{
    return 0;
}

void ev_on_timer(ev_timer_event_t *e, u32 ms)
{
    (void)e;
    (void)ms;
}

void ev_unon_timer(ev_timer_event_t *e)
{
    (void)e;
}

bool ev_timer_exist(ev_timer_event_t *e)
{
    (void)e;
    return FALSE;
}

/* --------------------------------------------------------- I2C device model */
static const uint16_t cht8305_mid = 0x5959;
static const uint16_t cht8305_vid = 0x8305;

void app_i2c_init(void)
{
    g_stub.n_i2c_init++;
}

uint8_t scan_i2c_addr(uint8_t address)
{
    g_stub.n_scan++;

    if (g_stub.present && address == (CHT8305_I2C_ADDRESS << 1)) {
        return address;
    }

    return 0xFF;
}

void drv_i2c_write_series(u8 slaveID, u32 addr, u32 addrLen, u8 *dataBuf, int dataLen)
{
    (void)slaveID;
    (void)addrLen;
    (void)dataBuf;
    (void)dataLen;

    if (g_stub.write_fail_budget > 0) {
        g_stub.write_fail_budget--;
        reg_i2c_status = FLD_I2C_NAK;
        return;
    }

    (void)addr;
    g_stub.n_i2c_write++;
    reg_i2c_status = 0;
}

void drv_i2c_read_series(u8 slaveID, u32 addr, u32 addrLen, u8 *dataBuf, int dataLen)
{
    (void)slaveID;
    (void)addrLen;

    if (g_stub.read_fail_budget > 0) {
        g_stub.read_fail_budget--;
        reg_i2c_status = FLD_I2C_NAK;
        return;
    }

    g_stub.n_i2c_read++;
    reg_i2c_status = 0;

    switch (addr) {
    case CHT8305_REG_MID:                       /* device id low word  */
        dataBuf[0] = (u8)(cht8305_mid >> 8);
        dataBuf[1] = (u8)(cht8305_mid & 0xFF);
        break;
    case CHT8305_REG_VID:                       /* device id high word */
        dataBuf[0] = (u8)(cht8305_vid >> 8);
        dataBuf[1] = (u8)(cht8305_vid & 0xFF);
        break;
    case CHT8305_REG_TMP:                       /* measurement burst  */
        if (dataLen >= 4) {
            dataBuf[0] = (u8)(g_stub.raw_temp >> 8);
            dataBuf[1] = (u8)(g_stub.raw_temp & 0xFF);
            dataBuf[2] = (u8)(g_stub.raw_hum >> 8);
            dataBuf[3] = (u8)(g_stub.raw_hum & 0xFF);
        }
        break;
    default:
        for (int i = 0; i < dataLen; i++) {
            dataBuf[i] = 0;
        }
        break;
    }
}

void sleep_ms(uint32_t ms)
{
    (void)ms;
    g_stub.n_delay++;
}

/* ------------------------------------------------------------- supply model */
u16 drv_get_adc_data(void)
{
    g_stub.n_adc++;
    return (u16)g_stub.adc_mv;
}

void drv_wd_clear(void)
{
}

/* ------------------------------------------------------- ZCL attribute layer */
status_t zcl_setAttrVal(u8 endpoint, u16 clusterId, u16 attrId, u8 *val)
{
    (void)endpoint;
    g_stub.n_setattr++;

    if (clusterId == ZCL_CLUSTER_MS_TEMPERATURE_MEASUREMENT &&
        attrId == ZCL_TEMPERATURE_MEASUREMENT_ATTRID_MEASUREDVALUE) {
        /* The attribute is int16 in native byte order, as zcl_setAttrVal copies it. */
        memcpy(&g_stub.temp_published, val, sizeof(g_stub.temp_published));
        g_stub.temp_count++;
    } else if (clusterId == ZCL_CLUSTER_MS_RELATIVE_HUMIDITY &&
               attrId == ZCL_RELATIVE_HUMIDITY_MEASUREMENT_ATTRID_MEASUREDVALUE) {
        memcpy(&g_stub.hum_published, val, sizeof(g_stub.hum_published));
        g_stub.hum_count++;
    }

    return 0;   /* ZCL_STA_SUCCESS */
}

zclAttrInfo_t *zcl_findAttribute(u8 ep, u16 cluster, u16 attr)
{
    (void)ep;
    (void)cluster;
    (void)attr;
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
    switch (type) {
    case ZCL_DATA_TYPE_UINT8:
    case ZCL_DATA_TYPE_UINT16:
    case ZCL_DATA_TYPE_UINT24:
    case ZCL_DATA_TYPE_UINT32:
    case ZCL_DATA_TYPE_INT8:
    case ZCL_DATA_TYPE_INT16:
    case ZCL_DATA_TYPE_INT24:
    case ZCL_DATA_TYPE_INT32:
        return TRUE;
    default:
        return FALSE;
    }
}

bool zb_bindingTblSearched(u16 cluster, u8 ep)
{
    (void)cluster;
    (void)ep;
    return g_stub.binding ? TRUE : FALSE;
}

bool zb_isDeviceJoinedNwk(void)
{
    return TRUE;
}

int zcl_reportingTab_restore(void)
{
    return 1;   /* no stored table: zcl_reportingTabInit() clears it */
}

int zcl_reportingTab_save(void)
{
    return NV_SUCC;
}

u8 zcl_sendReportAttrsCmd(u8 ep, epInfo_t *dst, u8 disableDefaultRsp, u8 direction,
                          u16 cluster, zclReportCmd_t *report)
{
    (void)ep;
    (void)dst;
    (void)disableDefaultRsp;
    (void)direction;
    (void)cluster;
    (void)report;

    g_stub.n_send++;
    return g_stub.send_status;
}

void app_setPollRate(uint32_t sec)
{
    (void)sec;
    g_stub.n_poll++;
}

/* --------------------------------------------- autonomous On/Off control */
bool onoff_get_one_device(void)
{
    return g_stub.one_device ? TRUE : FALSE;
}

bool app_edle_bind_tbl(void)
{
    return g_stub.bind_idle ? TRUE : FALSE;
}

aps_binding_entry_t *bindTblEntryGet(void)
{
    return bind_tbl;
}

void aps_group_list_get(u8 *counter, u16 *group_list)
{
    (void)group_list;
    *counter = 0;
}

aps_group_tbl_ent_t *aps_group_search(u16 groupAddr, u8 endpoint)
{
    (void)groupAddr;
    (void)endpoint;
    return NULL;
}

static status_t record_onoff_cmd(u8 ep, u8 command)
{
    g_stub.n_onoff_cmd++;
    g_stub.last_onoff_ep = ep;
    g_stub.last_onoff_cmd = command;

    return 0;   /* ZCL_STA_SUCCESS */
}

status_t zcl_onOff_on(u8 srcEp, epInfo_t *dst, u8 disableDefaultRsp, u8 seqNo)
{
    (void)dst;
    (void)disableDefaultRsp;
    (void)seqNo;

    return record_onoff_cmd(srcEp, ZCL_CMD_ONOFF_ON);
}

status_t zcl_onOff_off(u8 srcEp, epInfo_t *dst, u8 disableDefaultRsp, u8 seqNo)
{
    (void)dst;
    (void)disableDefaultRsp;
    (void)seqNo;

    return record_onoff_cmd(srcEp, ZCL_CMD_ONOFF_OFF);
}

status_t zcl_onOff_toggle(u8 srcEp, epInfo_t *dst, u8 disableDefaultRsp, u8 seqNo)
{
    (void)dst;
    (void)disableDefaultRsp;
    (void)seqNo;

    return record_onoff_cmd(srcEp, ZCL_CMD_ONOFF_TOGGLE);
}

ev_timer_event_t *ev_timer_taskPost(ev_timer_callback_t func, void *arg, u32 t_ms)
{
    g_stub.n_timer_post++;

    for (int i = 0; i < STUB_TIMER_POOL; i++) {
        if (!timer_pool[i].used) {
            timer_pool[i].used = 1;
            timer_pool[i].cb = func;
            timer_pool[i].data = arg;
            timer_pool[i].timeout = t_ms;
            return &timer_pool[i];
        }
    }

    return NULL;
}

u8 ev_timer_taskCancel(ev_timer_event_t **evt)
{
    if (evt && *evt) {
        (*evt)->used = 0;
        *evt = NULL;
        g_stub.n_timer_cancel++;
    }

    return 0;
}

ev_timer_event_t *stub_timer_entry(int index)
{
    if (index < 0 || index >= STUB_TIMER_POOL) {
        return NULL;
    }

    return &timer_pool[index];
}
