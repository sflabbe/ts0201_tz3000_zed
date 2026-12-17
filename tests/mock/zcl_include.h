/*
 * zcl_include.h - stub of the Telink ZCL/SDK surface used by the F01 host tests.
 *
 * Only the declarations the production translation units under test actually
 * reach are provided. Types, constants and the reportCfgInfo_t layout follow
 * tl_zigbee_sdk/zigbee/zcl/zcl.h and zcl_const.h at the pinned baseline
 * (upstream 9c2f404); the behaviour of every stub lives in the suite that
 * links it, not here.
 *
 * This is a test double, not a Zigbee stack: no packets, no addresses, no NV.
 */
#ifndef TESTS_MOCK_ZCL_INCLUDE_H
#define TESTS_MOCK_ZCL_INCLUDE_H

#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <stdbool.h>
#include <stddef.h>

typedef uint8_t  u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef int8_t   s8;
typedef int16_t  s16;
typedef int32_t  s32;
typedef uint32_t u24;
typedef int32_t  s24;
typedef u8       status_t;

#ifndef TRUE
#define TRUE  1
#define FALSE 0
#endif

#define _CODE_ZCL_
#define _attribute_packed_ __attribute__((packed))

#define BUILD_U16(lo, hi)       ((u16)(((hi) << 8) | (lo)))
#define BUILD_S16(lo, hi)       ((s16)BUILD_U16(lo, hi))
#define BUILD_U24(a, b, c)      ((u32)((a) | ((b) << 8) | ((c) << 16)))
#define BUILD_S24(a, b, c)      ((s32)(((a) | ((b) << 8) | ((c) << 16)) << 8) >> 8)
#define BUILD_U32(a, b, c, d)   ((u32)((a) | ((b) << 8) | ((c) << 16) | ((u32)(d) << 24)))
#define BUILD_S32(a, b, c, d)   ((s32)BUILD_U32(a, b, c, d))

/* ZCL data types (zcl_dataType.h) */
enum {
    ZCL_DATA_TYPE_UINT8 = 0x20,
    ZCL_DATA_TYPE_UINT16 = 0x21,
    ZCL_DATA_TYPE_UINT24 = 0x22,
    ZCL_DATA_TYPE_UINT32 = 0x23,
    ZCL_DATA_TYPE_INT8 = 0x28,
    ZCL_DATA_TYPE_INT16 = 0x29,
    ZCL_DATA_TYPE_INT24 = 0x2a,
    ZCL_DATA_TYPE_INT32 = 0x2b,
};

/* Cluster and attribute identifiers (zcl_const.h, zcl_powerCfg.h, ...) */
#define ZCL_CLUSTER_GEN_POWER_CFG                       0x0001
#define ZCL_CLUSTER_MS_TEMPERATURE_MEASUREMENT          0x0402
#define ZCL_CLUSTER_MS_RELATIVE_HUMIDITY                0x0405
#define ZCL_ATTRID_BATTERY_VOLTAGE                      0x0020
#define ZCL_ATTRID_BATTERY_PERCENTAGE_REMAINING         0x0021
#define ZCL_TEMPERATURE_MEASUREMENT_ATTRID_MEASUREDVALUE        0x0000
#define ZCL_RELATIVE_HUMIDITY_MEASUREMENT_ATTRID_MEASUREDVALUE  0x0000

#define REPORTABLE_CHANGE_MAX_ANALOG_SIZE   8
#ifndef ZCL_REPORTING_TABLE_NUM
#define ZCL_REPORTING_TABLE_NUM             4
#endif

typedef struct _attribute_packed_ {
    u16 profileID;
    u16 clusterID;
    u16 attrID;
    u16 minIntDft;
    u16 maxIntDft;
    u16 minInterval;
    u16 maxInterval;
    u16 minIntCnt;
    u16 maxIntCnt;
    u8  endPoint;
    u8  dataType;
    u8  reportableChange[REPORTABLE_CHANGE_MAX_ANALOG_SIZE];
    u8  prevData[REPORTABLE_CHANGE_MAX_ANALOG_SIZE];
    u8  used;
} reportCfgInfo_t;

typedef struct _attribute_packed_ {
    u8 reportNum;
    reportCfgInfo_t reportCfgInfo[ZCL_REPORTING_TABLE_NUM];
} zcl_reportingTab_t;

extern zcl_reportingTab_t reportingTab;

typedef struct {
    u16 attrID;
    u8  dataType;
    u16 minReportInt;
    u16 maxReportInt;
    u8  reportableChange[REPORTABLE_CHANGE_MAX_ANALOG_SIZE];
} zclCfgReportRec_t;

typedef struct {
    u16 id;
    u8  type;
    u8  access;
    u8 *data;
} zclAttrInfo_t;

typedef struct {
    u16 attrID;
    u8  dataType;
    u8 *attrData;
} zclReport_t;

typedef struct {
    u8         numAttr;
    zclReport_t attrList[];
} zclReportCmd_t;

/* ZCL on/off cluster (zcl_const.h, zcl_onoff.h) */
#define ZCL_CLUSTER_GEN_ON_OFF                          0x0006
#define ZCL_CMD_ONOFF_OFF                               0x00
#define ZCL_CMD_ONOFF_ON                                0x01
#define ZCL_CMD_ONOFF_TOGGLE                            0x02
#define ZCL_SWITCH_ACTION_ON_OFF                        0x00
#define ZCL_SWITCH_ACTION_OFF_ON                        0x01
#define ZCL_SWITCH_ACTION_TOGGLE                        0x02

/* APS surface used by src/app_on_off.c (aps_api.h, zb_af.h) */
#define HA_PROFILE_ID                                   0x0104
#define APS_BINDING_TABLE_NUM                           8
#define APS_GROUP_TABLE_NUM                             4
#define APS_SHORT_GROUPADDR_NOEP                        1
#define APS_SHORT_DSTADDR_WITHEP                        2
#define APS_LONG_DSTADDR_WITHEP                         3
#define ZCL_SEQ_NUM                                     0

typedef u8 extAddr_t[8];
typedef u8 addrExt_t[8];

typedef struct {
    union {
        u16       shortAddr;
        extAddr_t extAddr;
    };
} tl_zb_addr_t;

typedef struct {
    tl_zb_addr_t dstAddr;
    u16 profileId;
    u16 aliasSrcAddr;
    bool useAlias;
    u8  aliasSeqNum;
    u8  dstAddrMode;
    u8  dstEp;
    u8  txOptions;
    u8  radius;
} epInfo_t;

typedef struct _attribute_packed_ {
    u16 group_addr;
    u8  endpoints[8];
    u8  n_endpoints;
} aps_group_tbl_ent_t;

typedef struct _attribute_packed_ {
    extAddr_t extAddr;
    u8 dstEp;
} aps_binding_extaddr_t;

typedef struct _attribute_packed_ {
    u16 clusterId;
    u8  srcEp;
    u8  dstAddrMode;
    union _attribute_packed_ {
        u16 groupAddr;
        aps_binding_extaddr_t dstExtAddrInfo;
    };
    u8 used;
} aps_binding_entry_t;

typedef struct ev_timer_event_t {
    s32  (*cb)(void *);
    void *data;
    u32   timeout;
    u32   period;
    int   active;
    u8    used;
} ev_timer_event_t;

#define TL_SETSTRUCTCONTENT(s, v)   memset(&(s), (v), sizeof(s))
#define APS_DSTADDR_EP_NOTPRESETNT  0
#define ZCL_FRAME_SERVER_CLIENT_DIR 1
#define ZCL_FRAME_CLIENT_SERVER_DIR 1
#define NV_SUCC                     0

/* ZCL status values (zcl_const.h). Only the ones the production translation
 * units under test compare against are provided. */
#define ZCL_STA_SUCCESS                     0x00
#define ZCL_STA_FAILURE                     0x01
#define ZCL_STA_INSUFFICIENT_SPACE          0x89
#define ZCL_STA_NOT_FOUND                   0x8b
#define ZB_EXCEPTION_POST(x)
#define SYS_EXCEPTTION_ZB_ZCL_ENTRY 0

/* Debug hooks: the tests build without UART output, as the release does. */
#define APP_DEBUG(compile_flag, ...) do { (void)(compile_flag); } while (0)
#define DEBUG_REPORTING_EN           0

/* Stub API. Implementations: reporting/reporting_test.c for the reporting
 * suite, mock/stubs.c for the acquisition and sensor suites. */
u32  clock_time(void);
void ev_on_timer(ev_timer_event_t *e, u32 ms);
void ev_unon_timer(ev_timer_event_t *e);
bool ev_timer_exist(ev_timer_event_t *e);

zclAttrInfo_t *zcl_findAttribute(u8 ep, u16 cluster, u16 attr);
u8   zcl_getAttrSize(u8 type, u8 *data);
u8   zcl_getDataTypeLen(u8 type);
bool zcl_analogDataType(u8 type);
bool zb_bindingTblSearched(u16 cluster, u8 ep);
bool zb_isDeviceJoinedNwk(void);
int  zcl_reportingTab_restore(void);
int  zcl_reportingTab_save(void);
u8   zcl_sendReportAttrsCmd(u8 ep, epInfo_t *dst, u8 disableDefaultRsp, u8 direction,
                            u16 cluster, zclReportCmd_t *report);

/* ZCL on/off command API (zcl_onoff.h) */
status_t zcl_onOff_on(u8 srcEp, epInfo_t *dst, u8 disableDefaultRsp, u8 seqNo);
status_t zcl_onOff_off(u8 srcEp, epInfo_t *dst, u8 disableDefaultRsp, u8 seqNo);
status_t zcl_onOff_toggle(u8 srcEp, epInfo_t *dst, u8 disableDefaultRsp, u8 seqNo);

#define zcl_onOff_onCmd(a, b, c)        (zcl_onOff_on((a), (b), (c), ZCL_SEQ_NUM))
#define zcl_onOff_offCmd(a, b, c)       (zcl_onOff_off((a), (b), (c), ZCL_SEQ_NUM))
#define zcl_onOff_toggleCmd(a, b, c)    (zcl_onOff_toggle((a), (b), (c), ZCL_SEQ_NUM))

/* APS group and binding tables (aps_api.h) */
aps_binding_entry_t *bindTblEntryGet(void);
void aps_group_list_get(u8 *counter, u16 *group_list);
aps_group_tbl_ent_t *aps_group_search(u16 groupAddr, u8 endpoint);

/* Timer tasks (ev_timer.h) */
typedef s32 (*ev_timer_callback_t)(void *);
ev_timer_event_t *ev_timer_taskPost(ev_timer_callback_t func, void *arg, u32 t_ms);
u8   ev_timer_taskCancel(ev_timer_event_t **evt);
#define TL_ZB_TIMER_SCHEDULE(cb, arg, timeout)  (ev_timer_taskPost((cb), (arg), (timeout)))
#define TL_ZB_TIMER_CANCEL(evt)                 (ev_timer_taskCancel(evt))

/* Same contract as the SDK: number of entries that are used and reportable. */
u8 zcl_reportingEntryActiveNumGet(void);
void zcl_reportCfgInfoEntryUpdate(reportCfgInfo_t *pEntry, u8 endPoint, u16 profileId,
                                  u16 clusterId, zclCfgReportRec_t *pCfgReportRec);
void zcl_reportCfgInfoEntryClear(reportCfgInfo_t *pEntry);
void zcl_reportingTabInit(void);

#endif /* TESTS_MOCK_ZCL_INCLUDE_H */
