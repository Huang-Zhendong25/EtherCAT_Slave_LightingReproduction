/* 光源的固定 CoE 对象字典。这里定义 SDO 访问权限、读写回调和 PDO 映射。
 * F407 与 EtherCAT 都使用小端序，按声明的字节数拷贝数值即可。 */
#include "light_objects.h"
#include "light_aux.h"
#include "light_dac.h"
#include "applInterface.h"
#include "sampleappl.h"

LightRx lightRxImage;
LightTx lightTxImage;
/* 0x2005 逐项暂存，写 Commit 后才会整组校验和更新 DAC。 */
static uint8_t stagedMode;
static uint16_t stagedMa[6];

void LightObjects_Reset(void)
{
    stagedMode = 0;
    memset(stagedMa, 0, sizeof(stagedMa));
    memset(&lightRxImage, 0, sizeof(lightRxImage));
    memset(&lightTxImage, 0, sizeof(lightTxImage));
    Light_NewSession();
}

/* 每组描述符首项为子索引 0，表示最大子索引。RW 项仅允许 PRE-OP 写入。
 * RXP 和 TXP 的映射权限独立于 SDO 权限，主站不能用 SDO 改写门控命令。 */
#define RO8    { DEFTYPE_UNSIGNED8, 8, ACCESS_READ }
#define RO16   { DEFTYPE_UNSIGNED16, 16, ACCESS_READ }
#define RO32   { DEFTYPE_UNSIGNED32, 32, ACCESS_READ }
#define RW8    { DEFTYPE_UNSIGNED8, 8, ACCESS_READ | ACCESS_WRITE_PREOP }
#define RW16   { DEFTYPE_UNSIGNED16, 16, ACCESS_READ | ACCESS_WRITE_PREOP }
#define RXP    { DEFTYPE_UNSIGNED16, 16, ACCESS_READ | OBJACCESS_RXPDOMAPPING }
#define TXP    { DEFTYPE_UNSIGNED16, 16, ACCESS_READ | OBJACCESS_TXPDOMAPPING }
static const TSDOINFOENTRYDESC info[] = {RO8, RO16, RO16, RO32};
static const TSDOINFOENTRYDESC binding[] = {RO8, RW16};
static const TSDOINFOENTRYDESC diag[] = {
    RO8, {DEFTYPE_INTEGER16, 16, ACCESS_READ}, RO8, RO16, RO32, RO32,
    RO32, RO32, RO16, RO32, RO16
};
static const TSDOINFOENTRYDESC current[] = {RO8, RO16, RO16, RO16, RO16, RO16, RO16};
static const TSDOINFOENTRYDESC aux[] = {RO8, RW8, RW8, RW16, RW8};
static const TSDOINFOENTRYDESC setup[] = {RO8, RW8, RW16, RW16, RW16, RW16, RW16, RW16, RW16, RO8};
static const TSDOINFOENTRYDESC uid[] = {RO8, RO32, RO32, RO32};
static const TSDOINFOENTRYDESC dacDiag[] = {RO8, RO32, RO16};
static const TSDOINFOENTRYDESC rx[] = {RO8, RXP, RXP, RXP, RXP, RXP, RXP, RXP, RXP};
static const TSDOINFOENTRYDESC tx[] = {RO8, TXP, TXP};
static const TSDOINFOENTRYDESC rxMap[] = {RO8, RO32, RO32, RO32, RO32, RO32, RO32, RO32, RO32};
static const TSDOINFOENTRYDESC txMap[] = {RO8, RO32, RO32};
static const TSDOINFOENTRYDESC assign[] = {RO8, RO16};

/* 映射项依次编码 16 位索引、8 位子索引和 8 位长度。
 * 例如 0x70000110 表示 0x7000:01 的 16 位控制字。顺序须与 ESI 一致。 */
static struct { UINT16 count; UINT32 map[8]; } output = {8, {
    0x70000110, 0x70000210, 0x70000310, 0x70000410,
    0x70000510, 0x70000610, 0x70000710, 0x70000810
}};
static struct { UINT16 count; UINT32 map[2]; } input = {2, {0x60000110, 0x60000210}};
static UINT16 sm2[] = {1, 0x1600};
static UINT16 sm3[] = {1, 0x1A00};

/* 自定义回调也要给 SSC 提供首字供其检查子索引范围。
 * counts 的顺序对应下方 RECORD 的第 4 个参数，计算时扣除子索引 0。 */
#define COUNT(a) ((sizeof(a) / sizeof((a)[0])) - 1U)
static UINT16 counts[] = {COUNT(info), COUNT(binding), COUNT(diag), COUNT(current),
                          COUNT(aux), COUNT(setup), COUNT(uid), COUNT(dacDiag),
                          COUNT(tx), COUNT(rx)};

static UINT32 diagnostic(UINT8 sub)
{
    LightDiagnostics d = Light_Diagnostics();
    int16_t temp = 0;
    switch (sub) {
    /* 无效样本返回 0。主站须同时读取子索引 2，区分无效和实际的 0 °C。 */
    case 1: (void)LightAux_Temperature(&temp); return (uint16_t)temp;
    case 2: return LightAux_Temperature(&temp);
    case 3: return d.fault;
    case 4: return d.misses;
    case 5: return d.lostSync;
    case 6: return d.rejected;
    case 7: return d.communication;
    case 8: return 1U; /* DAC 诊断格式版本。旧固件此保留位读作 0，没有 0x2007。 */
    case 9: return (Light_Feedback().status & 2U) ? LIGHT_CYCLE_NS : 0U;
    case 10: return d.cycle;
    default: return 0;
    }
}

static UINT8 readValue(UINT16 index, UINT8 sub, UINT32 size, UINT16 *data, UINT8 complete)
{
    const LightSettings *c = Light_Settings();
    const TOBJECT *obj = OBJ_GetObjectHandle(index);
    UINT32 value = 0;
    if (complete) return ABORTIDX_UNSUPPORTED_ACCESS;
    if (!obj || sub > *(const UINT16 *)obj->pVarPtr) return ABORTIDX_SUBINDEX_NOT_EXISTING;
    if (size != obj->pEntryDesc[sub].BitLength / 8U || size > 4U)
        return ABORTIDX_PARAM_LENGTH_ERROR;
    if (!sub) value = *(const UINT16 *)obj->pVarPtr;
    else switch (index) {
    case 0x2000:
        /* 能力字 0x23 的位 0、1、5 分别表示中心六色、同步提交和读温度。 */
        value = sub == 1 ? LIGHT_PROTOCOL : (sub == 2 ? 0x23U : LIGHT_CALIBRATION);
        break;
    case 0x2001: value = c->lampId; break;
    case 0x2002: value = diagnostic(sub); break;
    /* 0x2003 提供上次成功提交的电流设定，使用前需核对 0x2005:09。 */
    case 0x2003: value = c->ma[sub - 1]; break;
    case 0x2004:
        switch (sub) {
        case 1: value = c->display; break;
        case 2: value = c->ledMode; break;
        case 3: value = c->ledPeriod; break;
        case 4: value = c->fan; break;
        }
        break;
    case 0x2005:
        if (sub == 1) value = stagedMode;
        else if (sub <= 7) value = stagedMa[sub - 2];
        else if (sub == 9) value = c->configured;
        break;
    case 0x2006: value = Light_UidWord(sub - 1U); break;
    /* 仅返回驱动缓存，诊断读取不访问 I²C，也不重新提交 DAC。 */
    case 0x2007: value = sub == 1 ? LightDac_LastError() : LightDac_LastDetail(); break;
    case 0x6000: value = sub == 1 ? lightTxImage.status : lightTxImage.applied; break;
    case 0x7000:
        if (sub == 1) value = lightRxImage.control;
        else if (sub == 2) value = lightRxImage.target;
        else value = lightRxImage.duty[sub - 3];
        break;
    default: return ABORTIDX_OBJECT_NOT_EXISTING;
    }
    memcpy(data, &value, size);
    return 0;
}

static UINT8 writeValue(UINT16 index, UINT8 sub, UINT32 size, UINT16 *data, UINT8 complete)
{
    const TOBJECT *obj = OBJ_GetObjectHandle(index);
    const LightSettings *c = Light_Settings();
    uint16_t v = 0, codes[6];
    if (complete) return ABORTIDX_UNSUPPORTED_ACCESS;
    if (!obj || !sub || sub > *(const UINT16 *)obj->pVarPtr) return ABORTIDX_SUBINDEX_NOT_EXISTING;
    if (size != obj->pEntryDesc[sub].BitLength / 8U || size > 2U)
        return ABORTIDX_PARAM_LENGTH_ERROR;
    memcpy(&v, data, size);
    /* SSC 的 OBJ_Write 已检查当前状态及各子索引的写权限，此处再校验业务取值。 */
    switch (index) {
    case 0x2001:
        if (v > LIGHT_MAX_ID) return ABORTIDX_VALUE_EXCEEDED;
        Light_SetId(v);
        break;
    case 0x2004:
        if ((sub == 1 && v > 1) || (sub == 2 && v > 2) ||
            (sub == 3 && v < 2) || (sub == 4 && v > 1)) return ABORTIDX_VALUE_EXCEEDED;
        Light_SetAux(sub == 1 ? v != 0U : c->display, sub == 2 ? (uint8_t)v : c->ledMode,
                     sub == 3 ? v : c->ledPeriod, sub == 4 ? v != 0U : c->fan);
        break;
    case 0x2005:
        /* 即使中途写错参数，旧配置也保持失效。只有向子索引 8 写 1
         * 且整组参数校验、所需 DAC 设置都成功，才重新置位 Configured。 */
        Light_Invalidate();
        if (sub == 1) {
            if (v > 1) return ABORTIDX_VALUE_EXCEEDED;
            stagedMode = (uint8_t)v;
        } else if (sub <= 7) {
            stagedMa[sub - 2] = v;
        } else if (sub == 8) {
            if (v != 1U || !c->lampId || !LightDac_Encode(stagedMa, codes) ||
                (!stagedMode && (stagedMa[3] || stagedMa[4] || stagedMa[5])))
                return ABORTIDX_VALUE_EXCEEDED;
            if (!Light_Configure(stagedMode, stagedMa)) return ABORTIDX_HARDWARE_ERROR;
        } else return ABORTIDX_READ_ONLY_ENTRY;
        break;
    default: return ABORTIDX_READ_ONLY_ENTRY;
    }
    return 0;
}

/* SSC 用空字符分隔对象名与子项名，用 0xFF 标记名称列表结束。
 * 字典按索引升序排列，末尾 0xFFFF 为结束标记。 */
#define ENTRY(i,type,kind,desc,labels,ptr,rd,wr) \
    {NULL,NULL,i,{type, (kind << 8) | COUNT(desc)},desc, \
     (const UCHAR *)(labels "\000\377"),ptr,rd,wr,0}
#define RECORD(i,desc,labels,n,wr) \
    ENTRY(i,DEFTYPE_RECORD,OBJCODE_REC,desc,labels,&counts[n],readValue,wr)
#define COLORS "R\0G\0B\0W\0A\0C"

TOBJECT ApplicationObjDic[] = {
    ENTRY(0x1600, DEFTYPE_PDOMAPPING, OBJCODE_REC, rxMap, "RxPDO mapping", &output, NULL, NULL),
    ENTRY(0x1A00, DEFTYPE_PDOMAPPING, OBJCODE_REC, txMap, "TxPDO mapping", &input, NULL, NULL),
    ENTRY(0x1C12, DEFTYPE_UNSIGNED16, OBJCODE_ARR, assign, "SM2 assignment", sm2, NULL, NULL),
    ENTRY(0x1C13, DEFTYPE_UNSIGNED16, OBJCODE_ARR, assign, "SM3 assignment", sm3, NULL, NULL),
    RECORD(0x2000, info, "Device\0Protocol\0Capabilities\0CalibrationID", 0, NULL),
    RECORD(0x2001, binding, "Binding\0LampID", 1, writeValue),
    RECORD(0x2002, diag, "Diagnostics\0Temperature\0Valid\0FaultCode\0Misses\0LostSync\0Rejected\0Communication\0DacDiagVersion\0CyclePeriodNs\0Cycle", 2, NULL),
    RECORD(0x2003, current, "Applied mA\0" COLORS, 3, NULL),
    RECORD(0x2004, aux, "Auxiliary\0DisplayEnable\0LED mode\0LED period ms\0Fan", 4, writeValue),
    RECORD(0x2005, setup, "Configuration\0Mode\0" COLORS "\0Commit\0Configured", 5, writeValue),
    RECORD(0x2006, uid, "BoardUID\0Word0\0Word1\0Word2", 6, NULL),
    RECORD(0x2007, dacDiag, "DAC diagnostics\0LastError\0LastDetail", 7, NULL),
    RECORD(0x6000, tx, "Feedback\0StatusWord\0AppliedCycle", 8, NULL),
    RECORD(0x7000, rx, "Command\0ControlWord\0TargetCycle\0" COLORS, 9, NULL),
    {NULL,NULL,0xFFFF,{0,0},NULL,NULL,NULL,NULL,NULL,0}
};
