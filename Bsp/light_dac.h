#ifndef LIGHT_DAC_H
#define LIGHT_DAC_H

#include <stdbool.h>
#include <stdint.h>

/* 上电时清零通道使能掩码，等待首次成功配置。 */
void LightDac_Init(void);
/* 按 R、G、B、W、A、C 传入每条支路导通时的平均电流（mA），0 禁用该色。
 * 函数只换算 DAC 码，六色均有效才更新输出数组。 */
bool LightDac_Encode(const uint16_t ma[6], uint16_t code[6]);
/* 依赖 SysTick 和 I2C1/2，仅允许主循环在禁光期间调用。
 * 更新失败后全部颜色保持禁用，直至重新配置成功。 */
bool LightDac_Set(const uint16_t ma[6]);
/* 位 0～5 分别表示六色已配置非零电流，供 PWM 准备和提交时核对。 */
uint8_t LightDac_EnabledMask(void);

#endif
