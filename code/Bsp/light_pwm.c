#include "light_pwm.h"
#include "light_dac.h"
#include "light_wave.h"
#include "main.h"

#define STREAM           DMA2_Stream5
#define STREAM_IRQ       DMA2_Stream5_IRQn
#define DMA_ERRORS       (DMA_HISR_TEIF5 | DMA_HISR_DMEIF5)
#define DMA_FINISHED     (DMA_ERRORS | DMA_HISR_TCIF5)
#define CLEAR_FLAGS      (DMA_HIFCR_CTCIF5 | DMA_HIFCR_CHTIF5 | DMA_HIFCR_CTEIF5 | \
                          DMA_HIFCR_CDMEIF5 | DMA_HIFCR_CFEIF5)
#define DMA_CONFIG       (DMA_SxCR_CHSEL_2 | DMA_SxCR_CHSEL_1 | DMA_SxCR_PL_1 | \
                          DMA_SxCR_PL_0 | DMA_SxCR_PSIZE_1 | DMA_SxCR_MSIZE_1 | \
                          DMA_SxCR_PINC | DMA_SxCR_TCIE | DMA_SxCR_TEIE | DMA_SxCR_DMEIE)
#define TIM1_MHZ         168U
#define TIM2_MHZ         84U
#define PHASE_US         20U
#define ARM_LIMIT_US     16U
#define DISABLE_POLLS    64U

/* 两块缓冲必须放在 DMA 可访问的 SRAM，避开 F407 的 CCM。
 * active 标记上一次成功提交的缓冲，主循环只写另一块。
 * DMA 普通模式每次仅输出一帧，缺少 SYNC0 时不会循环播放旧波形。 */
static uint32_t wave[2][LIGHT_WAVE_WORDS];
static volatile uint32_t generation;
static volatile uint8_t active;
static volatile uint8_t pendingMask;
static volatile bool ready;
static volatile bool running;
static volatile bool failed;
static volatile bool initialized;

static uint32_t Lock(void)
{
    const uint32_t previous = __get_PRIMASK();
    __disable_irq();
    return previous;
}

static void Unlock(uint32_t previous)
{
    __DMB();
    __set_PRIMASK(previous);
}

/* 调用方已屏蔽中断。正常换帧时只停止传输，让 GPIO 保持帧尾电平，
 * 确保连续满开帧之间不插入低脉冲。真正的禁光由 Cancel 执行。 */
static bool StopStream(void)
{
    unsigned polls = DISABLE_POLLS;
    STREAM->CR &= ~DMA_SxCR_EN;
    while ((STREAM->CR & DMA_SxCR_EN) != 0U && polls != 0U) {
        --polls;
    }
    TIM1->DIER = 0U;
    TIM1->CR1 = 0U;
    __DSB();
    if ((STREAM->CR & DMA_SxCR_EN) != 0U) {
        return false;
    }
    /* 软件停流也可能置位 TCIF，清掉 DMA 标志和 NVIC 挂起位，避免误报帧结束。 */
    DMA2->HIFCR = CLEAR_FLAGS;
    __DSB();
    NVIC_ClearPendingIRQ(STREAM_IRQ);
    return true;
}

/* 在临界区递增 generation，让被中断打断的 Prepare 恢复后放弃旧结果。 */
static void Cancel(bool fault)
{
    ++generation;
    ready = false;
    running = false;
    if (initialized && !StopStream()) {
        fault = true;
    }
    GPIOD->BSRR = LIGHT_CENTER_RESET;
    failed = fault;
}

void LightPwm_Init(void)
{
    const uint32_t key = Lock();
    __HAL_RCC_TIM1_CLK_ENABLE();
    __HAL_RCC_DMA2_CLK_ENABLE();
    __HAL_RCC_TIM1_FORCE_RESET();
    __HAL_RCC_TIM1_RELEASE_RESET();
    initialized = true;
    active = 0U;
    Cancel(false);
    HAL_NVIC_SetPriority(STREAM_IRQ, 1U, 0U);
    HAL_NVIC_EnableIRQ(STREAM_IRQ);
    Unlock(key);
}

void LightPwm_Off(void)
{
    const uint32_t key = Lock();
    Cancel(false);
    Unlock(key);
}

bool LightPwm_Prepare(const uint16_t duty[6])
{
    uint32_t key, ticket;
    unsigned bank, i;
    uint8_t mask = 0U;
    bool ok;
    if (duty == NULL) {
        return false;
    }
    key = Lock();
    if (!initialized || failed || ready) {
        Unlock(key);
        return false;
    }
    ticket = generation;
    bank = active ^ 1U;
    Unlock(key);

    /* 填充波形耗时较长，在临界区之外执行，让 SYNC0 中断仍能及时提交或关灯。 */
    for (i = 0; i < LIGHT_CHANNELS; ++i) {
        if (duty[i] != 0U) {
            mask |= (uint8_t)(1U << i);
        }
    }
    if ((mask & LightDac_EnabledMask()) != mask) {
        return false;
    }
    LightWave_Build(wave[bank], duty);
    /* 发布 ready 前完成全部 SRAM 写入，并检查计算期间是否发生了撤销或换帧。 */
    __DMB();
    key = Lock();
    ok = (ticket == generation && !ready && !failed);
    if (ok) {
        pendingMask = mask;
        ready = true;
    }
    Unlock(key);
    return ok;
}

static bool StartStream(unsigned bank, uint32_t capture)
{
    uint32_t elapsed;
    /* 依据 ES0182 第 2.2.19 节和 AN4031 第 4.9 节，交换 DMA2 的两个 AHB 端口。
     * P2M 模式下，递增的 PAR 从 SRAM 取波形，固定的 M0AR 通过存储器端口写 BSRR。
     * 使用直接模式，每个 TIM1 更新请求搬运一个 32 位字。 */
    STREAM->CR = DMA_CONFIG;
    STREAM->FCR = 0U;
    STREAM->PAR = (uint32_t)(uintptr_t)wave[bank];
    STREAM->M0AR = (uint32_t)(uintptr_t)&GPIOD->BSRR;
    STREAM->NDTR = LIGHT_WAVE_WORDS;

    /* 每帧以 SYNC0 为基准重新对齐。先关闭 DMA 请求，用 UG 装入首段 20 µs 周期。
     * 随后写入的 1 µs 周期留在预装载寄存器，到首次溢出时才生效。 */
    TIM1->CR1 = TIM_CR1_ARPE | TIM_CR1_URS;
    TIM1->PSC = 0U;
    TIM1->RCR = 0U;
    TIM1->ARR = PHASE_US * TIM1_MHZ - 1U;
    TIM1->EGR = TIM_EGR_UG;
    TIM1->SR = 0U;
    TIM1->ARR = TIM1_MHZ - 1U;
    __DMB();
    STREAM->CR = DMA_CONFIG | DMA_SxCR_EN;
    TIM1->DIER = TIM_DIER_UDE;
    if ((STREAM->CR & DMA_SxCR_EN) == 0U) {
        return false;
    }
    /* 把捕获至此已耗费的 TIM2 计数折算到 TIM1，超过 16 µs 则放弃本帧。
     * 实际首个边沿还受寄存器写入和 DMA 总线仲裁延迟影响。 */
    elapsed = TIM2->CNT - capture;
    if (elapsed > ARM_LIMIT_US * TIM2_MHZ) {
        return false;
    }
    TIM1->CNT = elapsed * (TIM1_MHZ / TIM2_MHZ);
    TIM1->CR1 = TIM_CR1_ARPE | TIM_CR1_URS | TIM_CR1_CEN;
    return true;
}

bool LightPwm_Commit(void)
{
    const uint32_t key = Lock();
    const uint32_t capture = TIM2->CCR1;
    const unsigned bank = active ^ 1U;
    bool ok = initialized && ready && !failed &&
              ((pendingMask & LightDac_EnabledMask()) == pendingMask);
    if (ok && running) {
        /* 仅在上一帧最后一个边沿之后、末尾关断字送出之前重装。
         * 每微秒传一个字，所以 NDTR 可直接与帧尾稳定区长度比较。 */
        ok = (STREAM->NDTR <= LIGHT_PWM_TAIL_US &&
              (STREAM->CR & DMA_SxCR_EN) != 0U &&
              (DMA2->HISR & DMA_FINISHED) == 0U);
        if (ok) {
            ok = StopStream();
        }
    }
    if (ok) {
        ok = StartStream(bank, capture);
    }
    if (ok) {
        ++generation;
        active = (uint8_t)bank;
        ready = false;
        running = true;
    } else {
        Cancel(true);
    }
    Unlock(key);
    return ok;
}

bool LightPwm_Failed(void)
{
    const uint32_t key = Lock();
    bool status;
    if (running && (((DMA2->HISR & DMA_FINISHED) != 0U) ||
                    ((STREAM->CR & DMA_SxCR_EN) == 0U))) {
        Cancel(true);
    }
    status = failed;
    Unlock(key);
    return status;
}

void LightPwm_DmaIRQ(void)
{
    const uint32_t key = Lock();
    /* 正常换帧会提前停流。运行时出现 TCIF 说明已送出关断字，按失效处理。 */
    if ((DMA2->HISR & DMA_FINISHED) != 0U) {
        if (running) {
            Cancel(true);
        } else {
            DMA2->HIFCR = CLEAR_FLAGS;
        }
    }
    Unlock(key);
}
