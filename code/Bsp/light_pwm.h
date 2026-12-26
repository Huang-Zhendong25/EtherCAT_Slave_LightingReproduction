#ifndef LIGHT_PWM_H
#define LIGHT_PWM_H

#include <stdbool.h>
#include <stdint.h>

/* GPIO 初始化后调用。此驱动独占 TIM1 和 DMA2 Stream5。 */
void LightPwm_Init(void);
/* 主循环准备一帧，按 R、G、B、W、A、C 传入 U16 占空比。已有待提交帧则拒绝覆盖。 */
bool LightPwm_Prepare(const uint16_t duty[6]);
/* 在 TIM2_CH1 捕获中断内提交，每个使能的 SYNC0 沿仅调用一次。
 * 返回 true 表示已启动定时器，首个门控电平要等第一次 DMA 请求才会写入。 */
bool LightPwm_Commit(void);
/* 立即禁光，撤销已备好或仍在计算的波形。应用层的锁存故障单独复位。 */
void LightPwm_Off(void);
bool LightPwm_Failed(void);
/* 由 DMA2_Stream5_IRQHandler 直接转入，避免 HAL 提前清除状态位。 */
void LightPwm_DmaIRQ(void);

#endif
