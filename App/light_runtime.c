#include "light_runtime.h"
#include "light_app.h"
#include "light_ssc.h"
#include "et1100.h"
#include "tim.h"

static enum { PROBING, ONLINE, STOPPED } runtime;
static volatile uint32_t millis;

/* 保存进入临界区前的中断屏蔽状态，允许嵌套调用。退出时只恢复原值，
 * 防止内层函数提前开放中断。DMB 保证共享数据按预期顺序可见。 */
uint32_t Light_Lock(void)
{
    uint32_t previous = __get_PRIMASK();
    __disable_irq();
    __DMB();
    return previous;
}

void Light_Unlock(uint32_t key)
{
    __DMB();
    __set_PRIMASK(key);
}

uint32_t Light_Ticks(void)
{
    return TIM2->CNT;
}

/* 0x2006:01～03 按 Word0、Word1、Word2 顺序返回板卡 UID，换站序不改变它。 */
uint32_t Light_UidWord(unsigned word)
{
    switch (word) {
    case 0U: return HAL_GetUIDw0();
    case 1U: return HAL_GetUIDw1();
    case 2U: return HAL_GetUIDw2();
    default: return 0U;
    }
}

void LightRuntime_EmergencyOff(void)
{
    /* 异常可能发生在初始化完成之前。直接停住定时器和 DMA，
     * 先预置 PD8～PD15 为低，再切为输出，不依赖 HAL 锁或延时。 */
    __disable_irq();
    __HAL_RCC_TIM1_FORCE_RESET();
    __HAL_RCC_DMA2_FORCE_RESET();
    __HAL_RCC_GPIOD_CLK_ENABLE();
    GPIOD->BSRR = 0xFF000000UL;
    MODIFY_REG(GPIOD->MODER, 0xFFFF0000UL, 0x55550000UL);
    __DSB();
}

void LightRuntime_Init(void)
{
    millis = 0U;
    runtime = PROBING;
    Light_Init();
    EscPort_Init();
}

static bool start_stack(void)
{
    /* 端口探测已按实装模块的 SYNC0 极性设置 PA0 上下拉，这里选择对应捕获沿。 */
    uint32_t polarity = EscPort_SyncRising() ? TIM_INPUTCHANNELPOLARITY_RISING
                                            : TIM_INPUTCHANNELPOLARITY_FALLING;
    __HAL_TIM_SET_CAPTUREPOLARITY(&htim2, TIM_CHANNEL_1, polarity);
    __HAL_TIM_CLEAR_FLAG(&htim2, TIM_FLAG_CC1 | TIM_FLAG_CC1OF);
    if (HAL_TIM_IC_Start_IT(&htim2, TIM_CHANNEL_1) != HAL_OK ||
        !LightSsc_Start() || EscPort_Failed()) {
        return false;
    }
    /* SSC 初始化成功后才开始计时，清掉预分频器装载产生的更新标志。 */
    __HAL_TIM_SET_COUNTER(&htim6, 0U);
    __HAL_TIM_CLEAR_FLAG(&htim6, TIM_FLAG_UPDATE);
    return HAL_TIM_Base_Start_IT(&htim6) == HAL_OK;
}

/* PDI 探测或运行失败后锁定禁光，继续服务辅助外设，修复后需重新启动。 */
static void stop_link(void)
{
    uint32_t key = Light_Lock();
    __HAL_TIM_DISABLE_IT(&htim2, TIM_IT_CC1);
    __HAL_TIM_DISABLE_IT(&htim6, TIM_IT_UPDATE);
    runtime = STOPPED;
    Light_LinkFault();
    Light_Unlock(key);
    EscPort_Abort();
}

void LightRuntime_Poll(void)
{
    Light_Poll();
    if (runtime == STOPPED) {
        return;
    }
    if (runtime == PROBING) {
        if (!EscPort_Ready()) {
            if (EscPort_Failed()) {
                stop_link();
            }
            return;
        }
        if (!start_stack()) {
            stop_link();
            return;
        }
        runtime = ONLINE;
    }
    if (!EscPort_Failed()) {
        LightSsc_Poll(millis);
    }
    if (EscPort_Failed()) {
        stop_link();
    }
}

void HAL_TIM_PeriodElapsedCallback(TIM_HandleTypeDef *timer)
{
    if (timer->Instance == TIM6) {
        /* 中断只累计毫秒并检查丢沿，主循环按累计值补调 SSC 定时服务。 */
        ++millis;
        Light_OnTick();
    }
}

void HAL_GPIO_EXTI_Callback(uint16_t pin)
{
    if (pin == ECAT_IRQ_N_Pin) {
        /* 只记录 IRQ，避免在此处抢占主循环正在执行的 SPI 事务。 */
        EscPort_IrqLatch();
    }
}
