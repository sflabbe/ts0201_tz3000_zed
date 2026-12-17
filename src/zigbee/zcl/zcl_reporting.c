/********************************************************************************************************
 * @file    zcl_reporting.c
 *
 * @brief   This is the source file for zcl_reporting
 *
 * @author  Zigbee Group
 * @date    2021
 *
 * @par     Copyright (c) 2021, Telink Semiconductor (Shanghai) Co., Ltd. ("TELINK")
 *          All rights reserved.
 *
 *          Licensed under the Apache License, Version 2.0 (the "License");
 *          you may not use this file except in compliance with the License.
 *          You may obtain a copy of the License at
 *
 *              http://www.apache.org/licenses/LICENSE-2.0
 *
 *          Unless required by applicable law or agreed to in writing, software
 *          distributed under the License is distributed on an "AS IS" BASIS,
 *          WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 *          See the License for the specific language governing permissions and
 *          limitations under the License.
 *
 *******************************************************************************************************/

/**********************************************************************
 * INCLUDES
 */
#include "zcl_include.h"
#include "app_utility.h"

#define REPORT_DEBUG_ENABLE     0

/* Retry backoff after a failed submission, in seconds. The first retry is one
 * second after the failure, then the delay doubles up to the cap. A failed
 * entry is never retried inside the same dispatch, so the number of Report
 * Attributes commands per invocation stays bounded. */
#define REPORT_RETRY_MIN_SEC    1
#define REPORT_RETRY_MAX_SEC    60

/**********************************************************************
 * TYPEDEFS
 */
typedef struct {
    reportCfgInfo_t *pEntry;   //table entry this slot is counting for
    u16 seconds;               //duration the timer is armed for, in seconds
    u8 retrySec;               //seconds left before the next retry, 0 when none
    u8 retryLevel;             //delay used for the last retry, 0 when no failure
    ev_timer_event_t timer;
} zcl_reportTimerEvt_t;

/**********************************************************************
 * GLOBAL VARIABLES
 */
zcl_reportingTab_t reportingTab;

/**********************************************************************
 * LOCAL VARIABLES
 */
static zcl_reportTimerEvt_t reportTimer[ZCL_REPORTING_TABLE_NUM];
static ev_timer_event_t reportingTimer;

/**********************************************************************
 * FUNCTIONS
 */
static void reportAttrTimerStart(void);
static void reportAttrTimerStop(zcl_reportTimerEvt_t *pTimerEvt);
static void reportAttrTimerArm(zcl_reportTimerEvt_t *pTimerEvt, reportCfgInfo_t *pEntry, u16 seconds);
static s32 reportAttrTimerCb(void *arg);

_CODE_ZCL_ bool reportableChangeValueChk(u8 dataType, u8 *curValue, u8 *prevValue, u8 *reportableChange);

/*********************************************************************
 * @fn      reportTimerSlotOf
 *
 * @brief   Runtime timer slot that belongs to a reporting table entry.
 *
 * @param   pEntry
 *
 * @return  timer slot, NULL when the entry is not in the table
 */
_CODE_ZCL_ static zcl_reportTimerEvt_t *reportTimerSlotOf(reportCfgInfo_t *pEntry)
{
    for (u8 i = 0; i < ZCL_REPORTING_TABLE_NUM; i++) {
        if (pEntry == &reportingTab.reportCfgInfo[i]) {
            return &reportTimer[i];
        }
    }

    return NULL;
}

/*********************************************************************
 * @fn      reportTimerElapsedSec
 *
 * @brief   Whole seconds already spent on an armed timer.
 *
 *          The timer layer keeps timer.timeout counting down from
 *          timer.period and feeds the sleep duration back through
 *          ev_timer_update(), so this difference is the only elapsed
 *          time that stays correct across deep sleep. Measuring it
 *          against clock_time() would not: that counter resumes where
 *          it stopped after a sleep.
 *
 * @param   pTimerEvt
 *
 * @return  elapsed seconds, 0 when not armed
 */
_CODE_ZCL_ static u16 reportTimerElapsedSec(zcl_reportTimerEvt_t *pTimerEvt)
{
    u32 period = pTimerEvt->timer.period;
    u32 remain = pTimerEvt->timer.timeout;

    if (!period || (remain > period)) {
        return 0;
    }

    return (u16)((period - remain) / 1000u);
}

/*********************************************************************
 * @fn      reportCountdownApply
 *
 * @brief   Remove elapsed time from both countdowns.
 *
 * @param   pEntry
 *          elapsedSec
 *
 * @return  None
 */
_CODE_ZCL_ static void reportCountdownApply(reportCfgInfo_t *pEntry, u16 elapsedSec)
{
    if (!elapsedSec) {
        return;
    }

    if (pEntry->minInterval && pEntry->minIntCnt) {
        pEntry->minIntCnt = (pEntry->minIntCnt > elapsedSec) ? (pEntry->minIntCnt - elapsedSec) : 0;
    }

    if (pEntry->maxInterval && (pEntry->maxInterval != 0xFFFF) && pEntry->maxIntCnt) {
        pEntry->maxIntCnt = (pEntry->maxIntCnt > elapsedSec) ? (pEntry->maxIntCnt - elapsedSec) : 0;
    }
}

/*********************************************************************
 * @fn      reportTimerAccount
 *
 * @brief   Apply the time already spent on an armed timer to the
 *          countdowns. Must be called immediately before the timer is
 *          cancelled or re-armed, because both reset the baseline the
 *          elapsed time is derived from.
 *
 * @param   pTimerEvt
 *
 * @return  None
 */
_CODE_ZCL_ static void reportTimerAccount(zcl_reportTimerEvt_t *pTimerEvt)
{
    if (!pTimerEvt->pEntry) {
        return;
    }

    u16 elapsedSec = reportTimerElapsedSec(pTimerEvt);

    reportCountdownApply(pTimerEvt->pEntry, elapsedSec);

    if (pTimerEvt->retrySec) {
        pTimerEvt->retrySec = (pTimerEvt->retrySec > elapsedSec) ? (u8)(pTimerEvt->retrySec - elapsedSec) : 0;
    }
}

/*********************************************************************
 * @fn      reportEntryCountdownsReload
 *
 * @brief   Restart both countdowns from the configured intervals. A zero
 *          minimum means "always eligible" and a zero maximum means "no
 *          periodic report", so the two are encoded differently.
 *
 * @param   pEntry
 *
 * @return  None
 */
_CODE_ZCL_ static void reportEntryCountdownsReload(reportCfgInfo_t *pEntry)
{
    pEntry->minIntCnt = (pEntry->minInterval == 0) ? 0 : pEntry->minInterval;
    pEntry->maxIntCnt = (pEntry->maxInterval == 0) ? 0xFFFF : pEntry->maxInterval;
}

/*********************************************************************
 * @fn      reportEntryServiceable
 *
 * @brief   Whether the entry can report at all: configured, not disabled
 *          and bound.
 *
 * @param   pEntry
 *
 * @return  TRUE or FALSE
 */
_CODE_ZCL_ static bool reportEntryServiceable(reportCfgInfo_t *pEntry)
{
    return pEntry->used && (pEntry->maxInterval != 0xFFFF) &&
           zb_bindingTblSearched(pEntry->clusterID, pEntry->endPoint);
}

/*********************************************************************
 * @fn      reportEntryMinElapsed
 *
 * @brief   Whether the minimum reporting interval has been satisfied.
 *
 * @param   pEntry
 *
 * @return  TRUE or FALSE
 */
_CODE_ZCL_ static bool reportEntryMinElapsed(reportCfgInfo_t *pEntry)
{
    return (pEntry->minInterval == 0) || (pEntry->minIntCnt == 0);
}

/*********************************************************************
 * @fn      reportEntryChanged
 *
 * @brief   Reportable-change test of the current value against the last
 *          reported value.
 *
 * @param   pEntry
 *          pAttrEntry
 *
 * @return  TRUE or FALSE
 */
_CODE_ZCL_ static bool reportEntryChanged(reportCfgInfo_t *pEntry, zclAttrInfo_t *pAttrEntry)
{
    u8 dataLen = zcl_getAttrSize(pAttrEntry->type, pAttrEntry->data);
    dataLen = (dataLen > REPORTABLE_CHANGE_MAX_ANALOG_SIZE) ? (REPORTABLE_CHANGE_MAX_ANALOG_SIZE) : (dataLen);

    if (!zcl_analogDataType(pAttrEntry->type)) {
        return memcmp(pEntry->prevData, pAttrEntry->data, dataLen) ? TRUE : FALSE;
    }

    return reportableChangeValueChk(pAttrEntry->type, pAttrEntry->data,
                                    pEntry->prevData, pEntry->reportableChange);
}

/*********************************************************************
 * @fn      reportEntryDue
 *
 * @brief   Whether a report should be submitted now. Evaluated at
 *          submission time, so a change that has gone away is not sent
 *          and a change that is still present is not lost.
 *
 * @param   pEntry
 *          pTimerEvt
 *          pAttrEntry
 *
 * @return  TRUE or FALSE
 */
_CODE_ZCL_ static bool reportEntryDue(reportCfgInfo_t *pEntry, zcl_reportTimerEvt_t *pTimerEvt, zclAttrInfo_t *pAttrEntry)
{
    if (pTimerEvt->retrySec) {
        return FALSE;                               /* waiting for its retry */
    }

    if (pEntry->maxInterval && (pEntry->maxInterval != 0xFFFF) && !pEntry->maxIntCnt) {
        return TRUE;                                /* periodic deadline reached */
    }

    if (!reportEntryMinElapsed(pEntry)) {
        return FALSE;
    }

    return reportEntryChanged(pEntry, pAttrEntry);
}

/*********************************************************************
 * @fn      reportEntryDueAttr
 *
 * @brief   Attribute of a table slot when that slot is due.
 *
 * @param   slot
 *
 * @return  attribute, NULL when the slot is not due
 */
_CODE_ZCL_ static zclAttrInfo_t *reportEntryDueAttr(u8 slot)
{
    reportCfgInfo_t *pEntry = &reportingTab.reportCfgInfo[slot];

    if (!reportEntryServiceable(pEntry)) {
        return NULL;
    }

    zclAttrInfo_t *pAttrEntry = zcl_findAttribute(pEntry->endPoint, pEntry->clusterID, pEntry->attrID);
    if (!pAttrEntry) {
        return NULL;
    }

    return reportEntryDue(pEntry, &reportTimer[slot], pAttrEntry) ? pAttrEntry : NULL;
}

/*********************************************************************
 * @fn      reportEntryNextEventSec
 *
 * @brief   Seconds until the next event this slot is waiting for: a
 *          pending retry, the minimum interval expiring, or the maximum
 *          reporting deadline. 0xFFFF when there is nothing to wait for.
 *
 * @param   pEntry
 *          pTimerEvt
 *
 * @return  seconds, or 0xFFFF
 */
_CODE_ZCL_ static u16 reportEntryNextEventSec(reportCfgInfo_t *pEntry, zcl_reportTimerEvt_t *pTimerEvt)
{
    u16 next = 0xFFFF;

    if (pTimerEvt->retrySec && (pTimerEvt->retrySec < next)) {
        next = pTimerEvt->retrySec;
    }

    if (pEntry->minInterval && pEntry->minIntCnt && (pEntry->minIntCnt < next)) {
        next = pEntry->minIntCnt;
    }

    if (pEntry->maxInterval && (pEntry->maxInterval != 0xFFFF) &&
        pEntry->maxIntCnt && (pEntry->maxIntCnt < next)) {
        next = pEntry->maxIntCnt;
    }

    return next;
}

/*********************************************************************
 * @fn      reportAttrTimerArm
 *
 * @brief   Arm one slot timer for the next event.
 *
 * @param   pTimerEvt
 *          pEntry
 *          seconds
 *
 * @return  None
 */
_CODE_ZCL_ static void reportAttrTimerArm(zcl_reportTimerEvt_t *pTimerEvt, reportCfgInfo_t *pEntry, u16 seconds)
{
    pTimerEvt->pEntry = pEntry;
    pTimerEvt->seconds = seconds;
    pTimerEvt->timer.cb = reportAttrTimerCb;
    pTimerEvt->timer.data = (void *)pTimerEvt;
    ev_on_timer(&pTimerEvt->timer, (u32)seconds * 1000);
}

/*********************************************************************
 * @fn      zcl_reportCfgInfoEntryClear
 *
 * @brief
 *
 * @param   pEntry
 *
 * @return  None
 */
_CODE_ZCL_ void zcl_reportCfgInfoEntryClear(reportCfgInfo_t *pEntry)
{
    if (pEntry) {
        zcl_reportTimerEvt_t *pTimerEvt = reportTimerSlotOf(pEntry);

        if (pTimerEvt) {
            reportAttrTimerStop(pTimerEvt);
            pTimerEvt->retrySec = 0;
            pTimerEvt->retryLevel = 0;
        }

        memset((u8 *)pEntry, 0, sizeof(reportCfgInfo_t));
    }
}

/*********************************************************************
 * @fn      zcl_reportCfgInfoEntryClear
 *
 * @brief
 *
 * @param   pEntry
 *
 * @return  None
 */
_CODE_ZCL_ void zcl_reportingTabInit(void)
{
    if (zcl_reportingTab_restore() != NV_SUCC) {
        reportingTab.reportNum = 0;

        for (u8 i = 0; i < ZCL_REPORTING_TABLE_NUM; i++) {
            reportCfgInfo_t *pEntry = &reportingTab.reportCfgInfo[i];

            zcl_reportCfgInfoEntryClear(pEntry);
        }
    } else {
        /* The restored countdowns resume, but nothing of the schedule that was
         * running before does: no wait is carried over, and no retry backoff
         * from the previous life outlives the table it belonged to. */
        for (u8 i = 0; i < ZCL_REPORTING_TABLE_NUM; i++) {
            reportAttrTimerStop(&reportTimer[i]);
            reportTimer[i].retrySec = 0;
            reportTimer[i].retryLevel = 0;
        }
    }
}

/*********************************************************************
 * @fn      zcl_reportingEntryActiveNumGet
 *
 * @brief
 *
 * @param   None
 *
 * @return  Number of active reporting table
 */
_CODE_ZCL_ u8 zcl_reportingEntryActiveNumGet(void)
{
    u8 cnt = 0;

    if (reportingTab.reportNum) {
        for (u8 i = 0; i < ZCL_REPORTING_TABLE_NUM; i++) {
            if (reportingTab.reportCfgInfo[i].used &&
               (reportingTab.reportCfgInfo[i].maxInterval != 0xFFFF)) {
                cnt++;
            }
        }
    }

    return cnt;
}

/*********************************************************************
 * @fn      zcl_reportCfgInfoEntryFind
 *
 * @brief
 *
 * @param   endpoint
 *          clusterId
 *          attrID
 *
 * @return  Reporting table entry
 */
_CODE_ZCL_ reportCfgInfo_t *zcl_reportCfgInfoEntryFind(u8 endpoint, u16 clusterId, u16 attrID)
{
    for (u8 i = 0; i < ZCL_REPORTING_TABLE_NUM; i++) {
        if (reportingTab.reportCfgInfo[i].used) {
            if ((reportingTab.reportCfgInfo[i].clusterID == clusterId) &&
                (reportingTab.reportCfgInfo[i].attrID == attrID) &&
                (reportingTab.reportCfgInfo[i].endPoint == endpoint)) {
                return &reportingTab.reportCfgInfo[i];
            }
        }
    }

    return NULL;
}

/*********************************************************************
 * @fn      zcl_reportCfgInfoEntryFreeGet
 *
 * @brief
 *
 * @param   None
 *
 * @return  Reporting table entry
 */
_CODE_ZCL_ reportCfgInfo_t *zcl_reportCfgInfoEntryFreeGet(void)
{
    for (u8 i = 0; i < ZCL_REPORTING_TABLE_NUM; i++) {
        if (reportingTab.reportCfgInfo[i].used == 0) {
            return &reportingTab.reportCfgInfo[i];
        }
    }

    return NULL;
}

/*********************************************************************
 * @fn      zcl_reportCfgInfoEntryRst2Default
 *
 * @brief
 *
 * @param   pEntry
 *
 * @return  None
 */
_CODE_ZCL_ void zcl_reportCfgInfoEntryRst(reportCfgInfo_t *pEntry)
{
    if (pEntry->used) {
        pEntry->minInterval = pEntry->minIntDft;
        pEntry->maxInterval = pEntry->maxIntDft;
        reportEntryCountdownsReload(pEntry);
        memset(pEntry->reportableChange, 0, REPORTABLE_CHANGE_MAX_ANALOG_SIZE);

        /* A default reset is a configuration change too, so the intervals
         * restart and the discarded wait is not credited to them. */
        zcl_reportTimerEvt_t *pTimerEvt = reportTimerSlotOf(pEntry);
        if (pTimerEvt) {
            reportAttrTimerStop(pTimerEvt);
            pTimerEvt->retrySec = 0;
            pTimerEvt->retryLevel = 0;
        }

        reportAttrTimerStart();
    }
}

/*********************************************************************
 * @fn      zcl_reportCfgInfoEntryUpdate
 *
 * @brief
 *
 * @param   pEntry
 *          endPoint
 *          profileId
 *          clusterId
 *          pCfgReportRec
 *
 * @return  None
 */
_CODE_ZCL_ void zcl_reportCfgInfoEntryUpdate(reportCfgInfo_t *pEntry, u8 endPoint, u16 profileId, u16 clusterId, zclCfgReportRec_t *pCfgReportRec)
{
    if (!pEntry->used) {
        //add new
        pEntry->profileID = profileId;
        pEntry->clusterID = clusterId;
        pEntry->endPoint = endPoint;
        pEntry->attrID = pCfgReportRec->attrID;
        pEntry->minIntDft = pCfgReportRec->minReportInt;
        pEntry->maxIntDft = pCfgReportRec->maxReportInt;
        pEntry->minInterval = pCfgReportRec->minReportInt;
        pEntry->maxInterval = pCfgReportRec->maxReportInt;
        pEntry->dataType = pCfgReportRec->dataType;
        if (zcl_analogDataType(pEntry->dataType)) {
            memcpy(pEntry->reportableChange, pCfgReportRec->reportableChange, zcl_getDataTypeLen(pEntry->dataType));
        }

        zclAttrInfo_t *pAttrEntry = zcl_findAttribute(pEntry->endPoint, pEntry->clusterID, pEntry->attrID);
        if (!pAttrEntry) {
            //should not happen.
            ZB_EXCEPTION_POST(SYS_EXCEPTTION_ZB_ZCL_ENTRY);
        }
        //u8 len = zcl_getAttrSize(pAttrEntry->type, pAttrEntry->data);
        //memcpy(pEntry->prevData, pAttrEntry->data, len);

        reportEntryCountdownsReload(pEntry);
        pEntry->used = 1;

        reportingTab.reportNum++;
    } else {
        //update
        pEntry->minInterval = pCfgReportRec->minReportInt;
        pEntry->maxInterval = pCfgReportRec->maxReportInt;
        reportEntryCountdownsReload(pEntry);
        if (zcl_analogDataType(pEntry->dataType)) {
            memcpy(pEntry->reportableChange, pCfgReportRec->reportableChange, zcl_getDataTypeLen(pEntry->dataType));
        }
    }

    /* A configuration change restarts the reporting intervals, so the pending
     * wait is discarded without crediting the time it had already run: the new
     * minInterval and maxInterval count in full from here. prevData is left
     * alone - the last reported value describes the attribute, not the
     * configuration - while the retry state belongs to the discarded schedule
     * and goes. The next report_handler() pass arms the slot again. */
    zcl_reportTimerEvt_t *pTimerEvt = reportTimerSlotOf(pEntry);
    if (pTimerEvt) {
        reportAttrTimerStop(pTimerEvt);
        pTimerEvt->retrySec = 0;
        pTimerEvt->retryLevel = 0;
    }
}

/*********************************************************************
 * @fn      reportableChangeValueChk
 *
 * @brief
 *
 * @param   dataType
 *          curValue
 *          prevValue
 *          reportableChange
 *
 * @return  TRUE or FALSE
 */
_CODE_ZCL_ bool reportableChangeValueChk(u8 dataType, u8 *curValue, u8 *prevValue, u8 *reportableChange)
{
    bool needReport = FALSE;

    switch (dataType) {
    case ZCL_DATA_TYPE_UINT8:
        {
            u8 P = prevValue[0];
            u8 C = curValue[0];
            u8 R = reportableChange[0];
            if (P > C) {
                needReport = ((P - C) >= R) ? TRUE : FALSE;
            } else if (P < C) {
                needReport = ((C - P) >= R) ? TRUE : FALSE;
            }
        }
        break;
    case ZCL_DATA_TYPE_UINT16:
        {
            u16 P = BUILD_U16(prevValue[0], prevValue[1]);
            u16 C = BUILD_U16(curValue[0], curValue[1]);
            u16 R = BUILD_U16(reportableChange[0], reportableChange[1]);

            if (P > C) {
                needReport = ((P - C) >= R) ? TRUE : FALSE;
            } else if (P < C) {
                needReport = ((C - P) >= R) ? TRUE : FALSE;
            }
        }
        break;
    case ZCL_DATA_TYPE_UINT24:
        {
            u24 P = BUILD_U24(prevValue[0], prevValue[1], prevValue[2]);//*((u24 *)prevValue);
            u24 C = BUILD_U24(curValue[0], curValue[1], curValue[2]);//*((u24 *)curValue);
            u24 R = BUILD_U24(reportableChange[0], reportableChange[1], reportableChange[2]);//*((u24 *)reportableChange);
            if (P > C) {
                needReport = ((P - C) >= R) ? TRUE : FALSE;
            } else if (P < C) {
                needReport = ((C - P) >= R) ? TRUE : FALSE;
            }
        }
        break;
    case ZCL_DATA_TYPE_UINT32:
        {
            u32 P = BUILD_U32(prevValue[0], prevValue[1], prevValue[2], prevValue[3]);//*((u32 *)prevValue);
            u32 C = BUILD_U32(curValue[0], curValue[1], curValue[2], curValue[3]);//*((u32 *)curValue);
            u32 R = BUILD_U32(reportableChange[0], reportableChange[1], reportableChange[2], reportableChange[3]);//*((u32 *)reportableChange);
            if (P > C) {
                needReport = ((P - C) >= R) ? TRUE : FALSE;
            } else if (P < C) {
                needReport = ((C - P) >= R) ? TRUE : FALSE;
            }
        }
        break;
    case ZCL_DATA_TYPE_INT8:
        {
            s8 P = (s8)prevValue[0];
            s8 C = (s8)curValue[0];
            s8 R = (s8)reportableChange[0];
            if (P > C) {
                needReport = ((P - C) >= R) ? TRUE : FALSE;
            } else if (P < C) {
                needReport = ((C - P) >= R) ? TRUE : FALSE;
            }
        }
        break;
    case ZCL_DATA_TYPE_INT16:
        {
            s16 P = BUILD_S16(prevValue[0], prevValue[1]);
            s16 C = BUILD_S16(curValue[0], curValue[1]);
            s16 R = BUILD_S16(reportableChange[0], reportableChange[1]);

            if (P > C) {
                needReport = ((P - C) >= R) ? TRUE : FALSE;
            } else if (P < C) {
                needReport = ((C - P) >= R) ? TRUE : FALSE;
            }
        }
        break;
    case ZCL_DATA_TYPE_INT24:
        {
            s24 P = BUILD_S24(prevValue[0], prevValue[1], prevValue[2]);//*((s24 *)prevValue);
            s24 C = BUILD_S24(curValue[0], curValue[1], curValue[2]);//*((s24 *)curValue);
            s24 R = BUILD_S24(reportableChange[0], reportableChange[1], reportableChange[2]);//*((s24 *)reportableChange);
            if (P > C) {
                needReport = ((P - C) >= R) ? TRUE : FALSE;
            } else if (P < C) {
                needReport = ((C - P) >= R) ? TRUE : FALSE;
            }
        }
        break;
    case ZCL_DATA_TYPE_INT32:
        {
            s32 P = BUILD_S32(prevValue[0], prevValue[1], prevValue[2], prevValue[3]);//*((s32 *)prevValue);
            s32 C = BUILD_S32(curValue[0], curValue[1], curValue[2], curValue[3]);//*((s32 *)curValue);
            s32 R = BUILD_S32(reportableChange[0], reportableChange[1], reportableChange[2], reportableChange[3]);//*((s32 *)reportableChange);
            if (P > C) {
                needReport = ((P - C) >= R) ? TRUE : FALSE;
            } else if (P < C) {
                needReport = ((C - P) >= R) ? TRUE : FALSE;
            }
        }
        break;
    /*
    case ZCL_DATA_TYPE_SINGLE_PREC:
        {
            float P = *((float *)prevValue);
            float C = *((float *)curValue);
            float R = *((float *)reportableChange);
            if (P > C) {
                needReport = ((P - C) >= R) ? TRUE : FALSE;
            } else if (P < C) {
                needReport = ((C - P) >= R) ? TRUE : FALSE;
            }
        }
        break;
    case ZCL_DATA_TYPE_DOUBLE_PREC:
        {
            double P = *((double *)prevValue);
            double C = *((double *)curValue);
            double R = *((double *)reportableChange);
            if (P > C) {
                needReport = ((P - C) >= R) ? TRUE : FALSE;
            } else if (P < C) {
                needReport = ((C - P) >= R) ? TRUE : FALSE;
            }
        }
        break;
    */
    default:
        break;
    }

    return needReport;
}

/*********************************************************************
 * @fn      reportAttrs
 *
 * @brief
 *
 * @param   None
 *
 * @return  None
 */
_CODE_ZCL_ static void reportAttrs(void)
{
    struct report_t {
        u8 numAttr;
        zclReport_t attr[2];
    };

    struct report_t report;

    /* Each slot is considered at most once per dispatch, so a failed
     * submission cannot keep the loop running and the number of Report
     * Attributes commands stays bounded by the table size. */
    bool attempted[ZCL_REPORTING_TABLE_NUM];

    memset((u8 *)attempted, 0, sizeof(attempted));

    for (u8 pass = 0; pass < ZCL_REPORTING_TABLE_NUM; pass++) {
        u8 slot[2];
        zclAttrInfo_t *pAttr[2];
        u8 numAttr = 0;
        u8 first = ZCL_REPORTING_TABLE_NUM;

        for (u8 i = 0; i < ZCL_REPORTING_TABLE_NUM; i++) {
            if (!attempted[i] && reportEntryDueAttr(i)) {
                first = i;
                break;
            }
        }

        if (first == ZCL_REPORTING_TABLE_NUM) {
            break;                                  /* nothing left to report */
        }

        reportCfgInfo_t *pFirst = &reportingTab.reportCfgInfo[first];

        memset((u8 *)&report, 0, sizeof(report));

        /* Up to two attributes of the same endpoint, profile and cluster share
         * one command. */
        for (u8 i = first; i < ZCL_REPORTING_TABLE_NUM && (numAttr < 2); i++) {
            reportCfgInfo_t *pEntry = &reportingTab.reportCfgInfo[i];

            if (attempted[i]) {
                continue;
            }

            if ((pEntry->clusterID != pFirst->clusterID) ||
                (pEntry->profileID != pFirst->profileID) ||
                (pEntry->endPoint != pFirst->endPoint)) {
                continue;
            }

            zclAttrInfo_t *pAttrEntry = reportEntryDueAttr(i);
            if (!pAttrEntry) {
                continue;
            }

            report.attr[numAttr].attrID = pAttrEntry->id;
            report.attr[numAttr].dataType = pAttrEntry->type;
            report.attr[numAttr].attrData = pAttrEntry->data;
            slot[numAttr] = i;
            pAttr[numAttr] = pAttrEntry;
            numAttr++;
            attempted[i] = 1;
        }

        if (!numAttr) {
            /* Unreachable: `first` was selected through reportEntryDueAttr().
             * Marking it keeps the loop finite if that ever changes. */
            attempted[first] = 1;
            continue;
        }

        report.numAttr = numAttr;

        epInfo_t dstEpInfo;
        TL_SETSTRUCTCONTENT(dstEpInfo, 0);

        dstEpInfo.dstAddrMode = APS_DSTADDR_EP_NOTPRESETNT;
        dstEpInfo.profileId = pFirst->profileID;

        status_t status = zcl_sendReportAttrsCmd(pFirst->endPoint, &dstEpInfo, TRUE,
                                                 ZCL_FRAME_SERVER_CLIENT_DIR, pFirst->clusterID,
                                                 (zclReportCmd_t *)&report);

        APP_DEBUG(DEBUG_REPORTING_EN, "ep: 0x%04x, cl: 0x%04x, attr: 0x%04x, num: %d, status: 0x%02x\r\n",
                pFirst->endPoint, pFirst->clusterID, report.attr[0].attrID, numAttr, status);

        for (u8 i = 0; i < numAttr; i++) {
            reportCfgInfo_t *pEntry = &reportingTab.reportCfgInfo[slot[i]];
            zclAttrInfo_t *pAttrEntry = pAttr[i];
            zcl_reportTimerEvt_t *pTimerEvt = &reportTimer[slot[i]];

            if (status == ZCL_STA_SUCCESS) {
                /* Submitted. This value is now the last reported one and a new
                 * reporting cycle starts, so the elapsed time of the previous
                 * wait is superseded by the reload. */
                u8 dataLen = zcl_getAttrSize(pAttrEntry->type, pAttrEntry->data);
                dataLen = (dataLen > REPORTABLE_CHANGE_MAX_ANALOG_SIZE) ? (REPORTABLE_CHANGE_MAX_ANALOG_SIZE) : (dataLen);

                memcpy(pEntry->prevData, pAttrEntry->data, dataLen);
                reportEntryCountdownsReload(pEntry);
                reportAttrTimerStop(pTimerEvt);
                pTimerEvt->retrySec = 0;
                pTimerEvt->retryLevel = 0;
            } else {
                /* Not submitted. Keep prevData, the deadlines and the
                 * eligibility. The retry delay doubles on each consecutive
                 * failure, which turns a persistent failure into one command
                 * per minute instead of one per wake. */
                reportTimerAccount(pTimerEvt);
                reportAttrTimerStop(pTimerEvt);

                pTimerEvt->retryLevel = pTimerEvt->retryLevel
                                      ? ((pTimerEvt->retryLevel >= (REPORT_RETRY_MAX_SEC / 2))
                                          ? REPORT_RETRY_MAX_SEC : (u8)(pTimerEvt->retryLevel * 2))
                                      : REPORT_RETRY_MIN_SEC;
                pTimerEvt->retrySec = pTimerEvt->retryLevel;

                reportAttrTimerArm(pTimerEvt, pEntry, pTimerEvt->retrySec);
            }
        }
    }
}

_CODE_ZCL_ static s32 reportingTimerCb(void *arg)
{
    reportAttrs();

    return -1;
}

_CODE_ZCL_ static void reportingTimerStart(void)
{
    if (!ev_timer_exist(&reportingTimer)) {
        reportingTimer.cb = reportingTimerCb;
        reportingTimer.data = NULL;
        ev_on_timer(&reportingTimer, 100);
    }
}

/*********************************************************************
 * @fn      reportAttrTimerCb
 *
 * @brief
 *
 * @param   arg
 *
 * @return  0 -- continue; -1 -- cancel
 */
_CODE_ZCL_ static s32 reportAttrTimerCb(void *arg)
{
    zcl_reportTimerEvt_t *pReportTimer = (zcl_reportTimerEvt_t *)arg;

    APP_DEBUG(REPORT_DEBUG_ENABLE, "reportAttrTimerCb: %x\r\n", (u32)pReportTimer);

    if (pReportTimer->pEntry) {
        reportCfgInfo_t *pEntry = pReportTimer->pEntry;

        /* The timer has run out, so this is the whole armed duration. Both
         * countdowns advance together, and a pending retry wait ends here. */
        reportTimerAccount(pReportTimer);

        pReportTimer->seconds = 0;
        pReportTimer->pEntry = NULL;

        APP_DEBUG(REPORT_DEBUG_ENABLE, "cID = %x, aID = %x, min = %d, max = %d\r\n",
              pEntry->clusterID, pEntry->attrID, pEntry->minIntCnt, pEntry->maxIntCnt);

        /* Re-arming here would be undone: the timer layer removes the timer
         * when this callback returns -1. report_handler() arms it again on the
         * next pass, from the countdowns this callback has just advanced. */
        if (reportEntryServiceable(pEntry)) {
            zclAttrInfo_t *pAttrEntry = zcl_findAttribute(pEntry->endPoint, pEntry->clusterID, pEntry->attrID);

            if (pAttrEntry && reportEntryDue(pEntry, pReportTimer, pAttrEntry)) {
                reportingTimerStart();
            }
        }
    }

    return -1;
}

/*********************************************************************
 * @fn      reportAttrTimerStop
 *
 * @brief
 *
 * @param   pTimerEvt
 *
 * @return  None
 */
_CODE_ZCL_ static void reportAttrTimerStop(zcl_reportTimerEvt_t *pTimerEvt)
{
    if (pTimerEvt->pEntry) {
        if (ev_timer_exist(&pTimerEvt->timer)) {
            ev_unon_timer(&pTimerEvt->timer);
        }

        pTimerEvt->pEntry = NULL;
        pTimerEvt->seconds = 0;
        /* retrySec survives: it belongs to the entry, not to the wait, so a
         * re-arm for an earlier deadline must not shorten the backoff. */
    }
}

/*********************************************************************
 * @fn      reportAttrTimerStart
 *
 * @brief
 *
 * @param   None
 *
 * @return  None
 */
_CODE_ZCL_ static void reportAttrTimerStart(void)
{
    for (u8 i = 0; i < ZCL_REPORTING_TABLE_NUM; i++) {
        reportCfgInfo_t *pEntry = &reportingTab.reportCfgInfo[i];
        zcl_reportTimerEvt_t *pTimerEvt = &reportTimer[i];

        if (!reportEntryServiceable(pEntry)) {
            reportTimerAccount(pTimerEvt);
            reportAttrTimerStop(pTimerEvt);
            continue;
        }

        zclAttrInfo_t *pAttrEntry = zcl_findAttribute(pEntry->endPoint, pEntry->clusterID, pEntry->attrID);
        if (!pAttrEntry) {
            reportTimerAccount(pTimerEvt);
            reportAttrTimerStop(pTimerEvt);
            continue;
        }

        if (reportEntryDue(pEntry, pTimerEvt, pAttrEntry)) {
            /* Eligible now; the dispatcher re-checks the value and the minimum
             * interval again at submission time. */
            reportTimerAccount(pTimerEvt);
            reportAttrTimerStop(pTimerEvt);
            reportingTimerStart();
            continue;
        }

        u16 next = reportEntryNextEventSec(pEntry, pTimerEvt);

        if (next == 0xFFFF) {
            reportTimerAccount(pTimerEvt);
            reportAttrTimerStop(pTimerEvt);
            continue;
        }

        if ((pTimerEvt->pEntry == pEntry) && (pTimerEvt->seconds == next)) {
            continue;                               /* already waiting for it */
        }

        /* Account the time already spent before restarting the wait, so a
         * re-arm for an earlier deadline cannot swallow it. */
        reportTimerAccount(pTimerEvt);
        reportAttrTimerStop(pTimerEvt);
        reportAttrTimerArm(pTimerEvt, pEntry, next);
    }
}

/*********************************************************************
 * @fn      report_handler
 *
 * @brief
 *
 * @param   None
 *
 * @return  None
 */
_CODE_ZCL_ void report_handler(void)
{
    if (zb_isDeviceJoinedNwk()) {
        reportAttrTimerStart();
    }
}
