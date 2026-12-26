/* Host-only substitutes. Never include on the target. */
#include <stddef.h>
#include <stdint.h>
#define TEMP_DQ_Pin (1U << 3)
#define STATUS_LED_N_Pin (1U << 3)
#define DISPLAY_SDA_Pin (1U << 11)
#define DISPLAY_SCL_Pin (1U << 12)
#define FAN_EN_Pin (1U << 12)
#define TEMP_DQ_GPIO_Port (&sensor)
#define FAN_EN_GPIO_Port (&fan_pin)
#define DISPLAY_SDA_GPIO_Port (&data_pin)
#define DISPLAY_SCL_GPIO_Port (&clk_pin)
#define STATUS_LED_N_GPIO_Port (&led_pin)
static struct { uint32_t IDR, BSRR; } sensor, fan_pin, data_pin, clk_pin, led_pin;
static struct { uint32_t CTRL, CYCCNT; } counter;
static struct { uint32_t DEMCR; } debug;
static struct { uint32_t CFGR; } bus = {1U};
static struct { uint32_t CR1, ARR, PSC, CNT, EGR, DIER, SR; } timer;
static uint32_t mock_ms;
#define RCC (&bus)
#define TIM7 (&timer)
#define DWT (&counter)
#define CoreDebug (&debug)
#define CoreDebug_DEMCR_TRCENA_Msk 1U
#define DWT_CTRL_CYCCNTENA_Msk 1U
#define RCC_CFGR_PPRE1 1U
#define TIM_CR1_OPM 8U
#define TIM_CR1_CEN 1U
#define TIM_SR_UIF 1U
#define TIM_EGR_UG 1U
#define TIM_DIER_UIE 1U
#define TIM7_IRQn 55U
#define SystemCoreClock 168000000U
#define HAL_GetTick() mock_ms
#define HAL_RCC_GetPCLK1Freq() 42000000U
#define __HAL_RCC_TIM7_CLK_ENABLE() ((void)0)
#define HAL_NVIC_ClearPendingIRQ(n) ((void)(n))
#define HAL_NVIC_SetPriority(n,p,s) ((void)(n), (void)(p), (void)(s))
#define HAL_NVIC_EnableIRQ(n) ((void)(n))
