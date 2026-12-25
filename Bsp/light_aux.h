#ifndef LIGHT_AUX_H
#define LIGHT_AUX_H

#include <stdbool.h>
#include <stdint.h>

/* 时钟和 GPIO 就绪后初始化，每轮主循环调用 Poll 推进温度和显示状态机。 */
void LightAux_Init(void);
/* lamp_id 直接作为显示编号。状态灯模式 0 灭、1 亮、2 按指定毫秒周期闪烁。 */
void LightAux_Set(uint16_t lamp_id, bool display, uint8_t led_mode,
                  uint16_t led_period_ms, bool fan);
void LightAux_Poll(void);
/* 温度单位为 0.1 °C。样本缺失、无效或过期时返回 false，保留调用者原值。 */
bool LightAux_Temperature(int16_t *deci_c);

/* 由 TIM7_IRQHandler 直接转入，在此处理并清除更新标志 UIF。 */
void LightAux_TimerIRQ(void);

#endif
