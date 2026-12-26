/* 主循环串行调用 SSC 和 SPI。物理 SYNC0 由 TIM2 中断直接交给 Light_OnSync，
 * 所以换光不必等待协议栈完成邮箱或过程数据处理。 */
#include "light_ssc.h"
#include "light_objects.h"
#include "et1100.h"
#include "applInterface.h"
#include "sampleappl.h"
#include "ecatappl.h"

/* 编译时检查结构体实际长度，避免字段或对齐方式变化破坏固定 PDO 映射。 */
typedef char RxSizeCheck[(sizeof(LightRx) == MAX_PD_OUTPUT_SIZE) ? 1 : -1];
typedef char TxSizeCheck[(sizeof(LightTx) == MAX_PD_INPUT_SIZE) ? 1 : -1];
static uint32_t lastMs;
static uint32_t lastEdge;
static bool acknowledgeSync;

/* ET1100 的脉宽寄存器为 0 时采用应答模式。PDI 必须读 0x098E
 * 释放 SYNC0，否则信号将保持有效，TIM2 无法捕获下一个有效沿。 */
static void acknowledgeIfNeeded(void)
{
    if (acknowledgeSync) {
        UINT8 status;
        HW_EscReadByte(status, 0x098EU);
    }
}

/* 邮箱会话开始和结束时都清空暂存参数，重连后由主站重新绑定灯号。 */
UINT16 APPL_StartMailboxHandler(void)
{
    LightObjects_Reset();
    return 0;
}

UINT16 APPL_StopMailboxHandler(void)
{
    LightObjects_Reset();
    return 0;
}

UINT16 APPL_GenerateMapping(UINT16 *inputBytes, UINT16 *outputBytes)
{
    /* 输入、输出按主站视角命名。主站输入对应从站 TxPDO。 */
    *inputBytes = sizeof(LightTx);
    *outputBytes = sizeof(LightRx);
    return 0;
}

/* PRE-OP → SAFE-OP 时校验主站的 DC 配置。未启用 SYNC0 或周期不符时
 * 返回 AL 状态码，禁止回退到自由运行，避免各灯独立换光。 */
UINT16 APPL_StartInputHandler(UINT16 *eventMask)
{
    UINT16 pulse;
    (void)eventMask;
    if (!bDcSyncActive || sSyncManOutPar.u16SyncType != SYNCTYPE_DCSYNC0 ||
        sSyncManInPar.u16SyncType != SYNCTYPE_DCSYNC0)
        return ALSTATUSCODE_DCINVALIDSYNCCFG;
    if (sSyncManOutPar.u32Sync0CycleTime != LIGHT_CYCLE_NS)
        return ALSTATUSCODE_DCSYNC0CYCLETIME;
    HW_EscReadWord(pulse, 0x0982U);
    acknowledgeSync = (pulse == 0U);
    acknowledgeIfNeeded();
    if (EscPort_Failed()) return ALSTATUSCODE_DCINVALIDSYNCCFG;
    Light_SetDc(true);
    return 0;
}

UINT16 APPL_StopInputHandler(void)
{
    Light_SetOperational(false);
    Light_SetDc(false);
    return 0;
}

UINT16 APPL_StartOutputHandler(void)
{
    /* 进入 OP 后开始接收控制字，仍须禁光握手、配置有效和 DC 锁定才可使能。 */
    Light_SetOperational(true);
    return 0;
}

UINT16 APPL_StopOutputHandler(void)
{
    Light_SetOperational(false);
    return 0;
}

void APPL_AckErrorInd(UINT16 transition)
{
    (void)transition; /* 主站确认 AL 错误时保留灯端故障，等待显式复位。 */
}

void APPL_OutputMapping(UINT16 *data)
{
    if (EscPort_Failed()) {
        Light_LinkFault();
        return;
    }
    /* 保存最近一次接收的 PDO 供 SDO 查询，能否提交由应用层另行校验。 */
    memcpy(&lightRxImage, data, sizeof(lightRxImage));
    Light_Receive(&lightRxImage);
}

void APPL_InputMapping(UINT16 *data)
{
    lightTxImage = Light_Feedback();
    memcpy(data, &lightTxImage, sizeof(lightTxImage));
}

void APPL_Application(void)
{
    /* SM2 到达时已在 OutputMapping 准备波形，k+1 沿由捕获中断提交。
     * 此周期回调有意留空，避免重复处理上一条命令。 */
}

bool LightSsc_Start(void)
{
    if (HW_Init() != 0U || MainInit() != 0U || EscPort_Failed()) return false;
    sSyncManOutPar.u16SyncTypesSupported = SYNCTYPE_DCSYNC0SUPP;
    sSyncManInPar.u16SyncTypesSupported = SYNCTYPE_DCSYNC0SUPP;
    lastEdge = Light_EdgeCount();
    lastMs = 0;
    return true;
}

void LightSsc_Poll(uint32_t milliseconds)
{
    uint32_t edge = Light_EdgeCount();
    unsigned budget = 8U;
    if (edge != lastEdge) {
        uint64_t dcNs;
        /* 先采集 TIM2 再发起 SPI 读。Light_Anchor 据此估算对应捕获沿的 DC 时间。 */
        uint32_t sampleTick = Light_Ticks();
        lastEdge = edge;
        if (!EscPort_ReadDcTime(&dcNs)) {
            Light_LinkFault();
            EscPort_Abort();
            return;
        }
        Light_Anchor(edge, dcNs, sampleTick);
        acknowledgeIfNeeded();
        Sync0_Isr();
    }
    /* 每轮最多处理一次 PDI 事件、补 8 个毫秒节拍，剩余积压留到下轮，
     * 给 MainLoop 中的 AL 状态机和邮箱处理保留执行机会。 */
    if (EscPort_IrqPending()) PDI_Isr();
    while (lastMs != milliseconds && budget-- && !EscPort_Failed()) {
        ++lastMs;
        ECAT_CheckTimer();
    }
    if (!EscPort_Failed()) MainLoop();
}
