/*
 * F407 光源板与 DPORT_ECAT_V2.0 的 ET1100 接口。
 * 依据 Beckhoff《ET1100 Hardware Description》Section III 6.3（表 64～68），
 * 以及《ESC Register Description》Section II 2.6、2.15。
 * SPI1 由主循环独占。从片选拉低到状态检查结束，其他任务和中断均不得插入 SPI 访问。
 */
#include "main.h"
#include "el9800hw.h"
#include <stddef.h>

#define EEPROM_WAIT_MS          1500U
#define SPI_SPIN_LIMIT          1024U
#define ET1100_END              0x3000UL  /* 寄存器和 8 KiB 双口 RAM 之后的首个无效地址 */
#define ET1100_PDI              0x0140U
#define ET1100_SPI_CONFIG       0x0150U
#define ET1100_READ_WAIT        3U
#define ET1100_WRITE            4U
#define ET1100_EXTEND           6U
#define SPI_FAULT_FLAGS         (SPI_SR_MODF | SPI_SR_OVR | SPI_SR_FRE | SPI_SR_CRCERR)

typedef enum { PORT_OFF, PORT_WAIT, PORT_PROBE, PORT_RUNNING } PortState;
static PortState state;
static volatile EscPortError fault;
static volatile uint32_t irqSequence;
static uint32_t handledSequence;
static uint32_t startupMs;
static uint32_t timerBase;
static uint16_t maskDepth;
static bool rising;
static bool inTransfer;

static bool loaded(void)
{
    return (ECAT_EEPROM_LOADED_GPIO_Port->IDR & ECAT_EEPROM_LOADED_Pin) != 0U;
}

/* PC4 手动片选。DSB 确保写操作完成，再留出片选建立或释放时间。 */
static void selectEsc(void)
{
    ECAT_CS_N_GPIO_Port->BSRR = ((uint32_t)ECAT_CS_N_Pin << 16U);
    __DSB();
    __NOP(); __NOP(); __NOP(); __NOP(); __NOP(); __NOP();
}

static void deselectEsc(void)
{
    ECAT_CS_N_GPIO_Port->BSRR = ECAT_CS_N_Pin;
    __DSB();
    __NOP(); __NOP(); __NOP(); __NOP(); __NOP(); __NOP();
}

/* 只锁存首个故障，后续 Abort 保留原始原因。运行时检测到故障后负责禁光。 */
static bool fail(EscPortError reason)
{
    if (fault == ESC_PORT_OK)
    {
        fault = reason;
    }
    return false;
}

void EscPort_Abort(void)
{
    (void)fail(ESC_PORT_ABORTED);
}

bool EscPort_Failed(void)
{
    if ((state == PORT_RUNNING) && !loaded())
    {
        (void)fail(ESC_PORT_EEPROM_LOST);
    }
    return fault != ESC_PORT_OK;
}

EscPortError EscPort_LastError(void)
{
    return fault;
}

/* 每个 SPI 标志都限制轮询次数，即使毫秒时基停滞也能退出。 */
static bool waitFlag(uint32_t mask, uint32_t target)
{
    uint32_t n;
    for (n = 0U; n < SPI_SPIN_LIMIT; ++n)
    {
        const uint32_t sr = SPI1->SR;
        if ((sr & SPI_FAULT_FLAGS) != 0U)
        {
            return fail(ESC_PORT_SPI_HARDWARE);
        }
        if ((sr & mask) == target)
        {
            return true;
        }
    }
    return fail(ESC_PORT_SPI_TIMEOUT);
}

static bool exchange(uint8_t out, uint8_t *in)
{
    if (!waitFlag(SPI_SR_TXE, SPI_SR_TXE))
    {
        return false;
    }
    *(__IO uint8_t *)&SPI1->DR = out;
    if (!waitFlag(SPI_SR_RXNE, SPI_SR_RXNE))
    {
        return false;
    }
    *in = *(__IO uint8_t *)&SPI1->DR;
    return true;
}

/* 模式 3、正常采样时，重新选中 ESC 但不送时钟，MISO 高表示上次访问成功。
 * 先检查再向上层交付数据，防止使用帧格式错误的读结果。
 * 短访问后需给下一次 AL 事件头留出 240 ns，168 MHz 下 48 个 NOP 已超过此间隔。 */
static bool previousAccessValid(void)
{
    uint32_t n;
    bool ok;
    selectEsc();
    ok = (ECAT_SPI_MISO_GPIO_Port->IDR & ECAT_SPI_MISO_Pin) != 0U;
    deselectEsc();
    for (n = 0U; n < 48U; ++n)
    {
        __NOP();
    }
    return ok;
}

static bool burst(uint16_t addr, uint8_t *data, uint16_t size, bool write)
{
    uint8_t ignored, eventLo, eventHi;
    const uint8_t cmd = write ? ET1100_WRITE : ET1100_READ_WAIT;
    const uint32_t end = (uint32_t)addr + size;
    const bool extended = end > 0x2000UL;
    const uint8_t cmd0 = extended ? ET1100_EXTEND : cmd;
    uint16_t i;
    uint32_t start;
    bool ok = false;

    if (size == 0U)
    {
        return fault == ESC_PORT_OK;
    }
    if (fault != ESC_PORT_OK)
    {
        return false;
    }
    if ((state != PORT_RUNNING && state != PORT_PROBE) || data == NULL || end > ET1100_END)
    {
        return fail(ESC_PORT_INVALID_ACCESS);
    }
    if (__get_IPSR() != 0U || inTransfer)
    {
        return fail(ESC_PORT_REENTRY);
    }
    if (!loaded())
    {
        return fail(ESC_PORT_EEPROM_LOST);
    }
    inTransfer = true;
    start = HAL_GetTick();
    selectEsc();

    /* 前两字节依次发送 A12..A5 和 A4..A0 加 3 位命令，同时接收 AL 事件头。
     * 只要访问范围越过 0x1FFF，就用扩展命令，第三字节带高地址位及实际命令。
     * 数据区按原字节顺序传输，不能随地址一起交换字节序。 */
    if (!exchange((uint8_t)(addr >> 5U), &eventLo) ||
        !exchange((uint8_t)((addr << 3U) | cmd0), &eventHi))
    {
        goto finish;
    }
    if (extended && !exchange((uint8_t)(((addr >> 8U) & 0xE0U) | (cmd << 2U)), &ignored))
    {
        goto finish;
    }
    /* READ_WAIT 命令在地址之后额外发送一个等待字节，供 ESC 预取首字节。 */
    if (!write && !exchange(0xFFU, &ignored))
    {
        goto finish;
    }
    for (i = 0U; i < size; ++i)
    {
        if (write)
        {
            if (!exchange(data[i], &ignored))
            {
                goto finish;
            }
        }
        else
        {
            /* MOSI 为 0 时 ESC 继续预取，读最后一个字节时必须发 0xFF 终止。 */
            if (!exchange((i == size - 1U) ? 0xFFU : 0U, &data[i]))
            {
                goto finish;
            }
        }
        /* 长报文每 16 字节检查一次 EEPROM_LOADED 和总耗时，覆盖整笔传输超时。 */
        if ((i & 15U) == 15U && (!loaded() || fault != ESC_PORT_OK))
        {
            (void)fail(ESC_PORT_EEPROM_LOST);
            goto finish;
        }
        if ((i & 15U) == 15U && HAL_GetTick() - start > (2U + size / 128U))
        {
            (void)fail(ESC_PORT_SPI_TIMEOUT);
            goto finish;
        }
    }
    ok = waitFlag(SPI_SR_TXE | SPI_SR_BSY, SPI_SR_TXE);
finish:
    deselectEsc();
    if (ok)
    {
        /* MISO 断线后可能被上拉，单看状态位会误判成功。
         * AL 事件头含保留位，两个字节全为 0xFF 时拒绝本次数据。 */
        if (!loaded())
        {
            ok = fail(ESC_PORT_EEPROM_LOST);
        }
        else if (!previousAccessValid() || (eventLo == 0xFFU && eventHi == 0xFFU))
        {
            ok = fail(ESC_PORT_SPI_STATUS);
        }
    }
    inTransfer = false;
    return ok && fault == ESC_PORT_OK;
}

static bool verifyPdi(void)
{
    uint8_t info[10], pdi[2], config[2];
    uint32_t mask, echo;
    if (!burst(ESC_INFO_OFFSET, info, sizeof(info), false) ||
        !burst(ET1100_PDI, pdi, sizeof(pdi), false) ||
        !burst(ET1100_SPI_CONFIG, config, sizeof(config), false))
    {
        return false;
    }
    /* 核对 ET1100 的类型、修订号、8 个 FMMU、8 个 SM 和 8 KiB 双口 RAM。 */
    if (info[0] != 0x11U || info[1] != 0x00U || info[4] != 8U ||
        info[5] != 8U || info[6] != 8U)
    {
        return fail(ESC_PORT_IDENTIFICATION);
    }
    /* 0x0140 选择 SPI 从接口，0x0141[0] 为 0 时由 PDI 设置 AL 状态。
     * 0x0150 要求模式 3、IRQ 和片选低有效、正常采样。IRQ 可用推挽或开漏。
     * SSC 直接读 0x0220，故无需限定 0x0150[6] 指定的事件头字节序。 */
    if (pdi[0] != 0x05U || (pdi[1] & 1U) != 0U || (config[0] & 0x3BU) != 0x03U)
    {
        return fail(ESC_PORT_PDI_CONFIG);
    }
    /* 0x0008[3:2] 检查 64 位 DC 能力，0x0141[2] 检查同步单元已启用，
     * 0x0151[2] 检查引脚用作 SYNC0 输出。位 1 决定捕获极性。 */
    if ((info[8] & 0x0CU) != 0x0CU || (pdi[1] & 0x04U) == 0U ||
        (config[1] & 0x04U) == 0U)
    {
        return fail(ESC_PORT_DC_CONFIG);
    }
    rising = (config[1] & 0x02U) != 0U;

    /* 通过 AL 事件掩码寄存器写入并读回测试值，再写零并核验。
     * 这样能检查 SPI 双向访问，并在 SSC 初始化前屏蔽事件，无需改写 EEPROM。 */
    mask = 0x00000093UL;
    if (!burst(ESC_AL_EVENTMASK_OFFSET, (uint8_t *)&mask, 4U, true) ||
        !burst(ESC_AL_EVENTMASK_OFFSET, (uint8_t *)&echo, 4U, false))
    {
        return false;
    }
    mask = 0U;
    if (!burst(ESC_AL_EVENTMASK_OFFSET, (uint8_t *)&mask, 4U, true))
    {
        return false;
    }
    if (echo != 0x00000093UL ||
        !burst(ESC_AL_EVENTMASK_OFFSET, (uint8_t *)&echo, 4U, false) || echo != 0U)
    {
        return fail(ESC_PORT_EVENT_MASK);
    }
    return true;
}

void EscPort_Init(void)
{
    const uint32_t cr1Mask = SPI_CR1_MSTR | SPI_CR1_CPOL | SPI_CR1_CPHA |
        SPI_CR1_DFF | SPI_CR1_LSBFIRST | SPI_CR1_SSI | SPI_CR1_SSM |
        SPI_CR1_RXONLY | SPI_CR1_BIDIMODE | SPI_CR1_CRCEN | SPI_CR1_BR;
    const uint32_t cr1Value = SPI_CR1_MSTR | SPI_CR1_CPOL | SPI_CR1_CPHA |
        SPI_CR1_SSI | SPI_CR1_SSM | SPI_BAUDRATEPRESCALER_16;

    if (__get_IPSR() != 0U || inTransfer)
    {
        (void)fail(ESC_PORT_REENTRY);
        return;
    }
    state = PORT_OFF;
    fault = ESC_PORT_OK;
    maskDepth = 0U;
    handledSequence = irqSequence;
    rising = false;
    deselectEsc();
    /* 与 CubeMX 配置交叉核对。SPI1 主机、模式 3、8 位、软件片选，
     * 84 MHz 经 16 分频得到 5.25 MHz。轮询传输期间不允许 DMA 或 SPI 中断接管。 */
    if ((SPI1->CR1 & cr1Mask) != cr1Value ||
        (SPI1->CR2 & (SPI_CR2_FRF | SPI_CR2_RXDMAEN | SPI_CR2_TXDMAEN |
                      SPI_CR2_RXNEIE | SPI_CR2_TXEIE | SPI_CR2_ERRIE)) != 0U)
    {
        (void)fail(ESC_PORT_SPI_CONFIG);
        return;
    }
    SET_BIT(SPI1->CR1, SPI_CR1_SPE);
    timerBase = startupMs = HAL_GetTick();
    state = PORT_WAIT;
}

bool EscPort_Ready(void)
{
    if (EscPort_Failed())
    {
        return false;
    }
    if (state == PORT_RUNNING)
    {
        return true;
    }
    if (state != PORT_WAIT || __get_IPSR() != 0U)
    {
        return false;
    }
    if (!loaded())
    {
        if (HAL_GetTick() - startupMs >= EEPROM_WAIT_MS)
        {
            (void)fail(ESC_PORT_EEPROM_TIMEOUT);
        }
        return false;
    }
    state = PORT_PROBE;
    if (!verifyPdi())
    {
        return false;
    }
    /* 在 PA0 的 TIM2_CH1 捕获启动前配置空闲电平和有效沿。
     * 例如 0x0151 为 0x44 时取下降沿，为 0x46 时取上升沿。 */
    if ((TIM2->CCER & TIM_CCER_CC1E) != 0U ||
        (TIM2->CCMR1 & TIM_CCMR1_CC1S) != TIM_CCMR1_CC1S_0)
    {
        return fail(ESC_PORT_DC_CONFIG);
    }
    MODIFY_REG(GPIOA->PUPDR, GPIO_PUPDR_PUPD0, (rising ? GPIO_PULLDOWN : GPIO_PULLUP));
    MODIFY_REG(TIM2->CCER, TIM_CCER_CC1P | TIM_CCER_CC1NP, (rising ? 0U : TIM_CCER_CC1P));
    TIM2->SR = ~(TIM_SR_CC1IF | TIM_SR_CC1OF);
    handledSequence = irqSequence;
    state = PORT_RUNNING;
    return !EscPort_Failed();
}

bool EscPort_SyncRising(void)
{
    return rising;
}

bool EscPort_ReadDcTime(uint64_t *ns)
{
    uint64_t value;
    /* 读 0x0910 时 PDI 锁存 64 位时间，连续取完 8 字节可避免高低字跨越进位。 */
    if (ns == NULL || state != PORT_RUNNING ||
        !burst(ESC_SYSTEMTIME_OFFSET, (uint8_t *)&value, 8U, false))
    {
        return false;
    }
    *ns = value;
    return true;
}

void EscPort_IrqLatch(void)
{
    ++irqSequence;
}

bool EscPort_IrqPending(void)
{
    uint32_t seen;
    bool edge;
    if (state != PORT_RUNNING || maskDepth != 0U || inTransfer || EscPort_Failed())
    {
        return false;
    }
    /* 中断只递增序号，主循环只更新已处理序号。读取后新到的边沿留给下一轮。 */
    seen = irqSequence;
    edge = (seen != handledSequence);
    handledSequence = seen;
    return edge || ((ECAT_IRQ_N_GPIO_Port->IDR & ECAT_IRQ_N_Pin) == 0U);
}

/* 允许 SSC 嵌套屏蔽前台事件分发，恢复时必须逐层配对。
 * 期间 EXTI1 仍记录边沿，TIM2 捕获及输出保护也可随时抢占主循环。 */
void EscPort_MaskEvents(void)
{
    if (maskDepth == 0xFFFFU)
    {
        (void)fail(ESC_PORT_REENTRY);
        return;
    }
    ++maskDepth;
}

void EscPort_UnmaskEvents(void)
{
    if (maskDepth == 0U)
    {
        (void)fail(ESC_PORT_REENTRY);
        return;
    }
    --maskDepth;
}

UINT8 HW_Init(void)
{
    return EscPort_Ready() ? 0U : 1U;
}

void HW_Release(void)
{
    state = PORT_OFF;
    deselectEsc();
    CLEAR_BIT(SPI1->CR1, SPI_CR1_SPE);
}

void HW_EscRead(MEM_ADDR *dst, UINT16 addr, UINT16 size)
{
    if (!burst(addr, (uint8_t *)dst, size, false) && dst != NULL)
    {
        /* 失败时丢弃旧帧或半帧。SSC 的目标地址可能未按 4 字节对齐，
         * 用 volatile 字节写，防止编译器生成要求字对齐的批量清零指令。 */
        volatile uint8_t *bytes = (volatile uint8_t *)dst;
        UINT16 i;
        for (i = 0U; i < size; ++i)
        {
            bytes[i] = 0U;
        }
    }
}

void HW_EscWrite(MEM_ADDR *src, UINT16 addr, UINT16 size)
{
    (void)burst(addr, (uint8_t *)src, size, true);
}

void HW_EscReadIsr(MEM_ADDR *dst, UINT16 addr, UINT16 size)
{
    HW_EscRead(dst, addr, size);
}

void HW_EscWriteIsr(MEM_ADDR *src, UINT16 addr, UINT16 size)
{
    HW_EscWrite(src, addr, size);
}

UINT16 HW_GetALEventRegister(void)
{
    UINT16 value;
    HW_EscReadWord(value, ESC_AL_EVENT_OFFSET);
    return value;
}

UINT16 HW_GetALEventRegister_Isr(void)
{
    return HW_GetALEventRegister();
}

UINT32 HW_GetTimer(void)
{
    return (UINT32)(HAL_GetTick() - timerBase);
}

void HW_ClearTimer(void)
{
    timerBase = HAL_GetTick();
}
