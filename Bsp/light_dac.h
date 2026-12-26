#ifndef LIGHT_DAC_H
#define LIGHT_DAC_H

#include <stdbool.h>
#include <stdint.h>

/* 上电时清零通道使能掩码，等待首次成功配置。 */
void LightDac_Init(void);
/* 按 R、G、B、W、A、C 传入每条支路导通时的平均电流（mA），0 禁用该色。
 * 函数只换算 DAC 码，六色均有效才更新输出数组。 */
bool LightDac_Encode(const uint16_t ma[6], uint16_t code[6]);
/* 依赖 SysTick 和 I2C1/2，仅允许主循环在拉低 PWM 门控后调用。
 * 易失设定逐通道生效。任一失败时模拟电压可能已改变，全部颜色仍保持禁用，
 * 直至整组重新配置、校验并等待稳定成功。 */
bool LightDac_Set(const uint16_t ma[6]);
/* 位 0～5 分别表示六色已配置非零电流，供 PWM 准备和提交时核对。 */
uint8_t LightDac_EnabledMask(void);
/* 最近一次配置的总线错误。开始新配置或重试成功后均清零。
 * [31:24] DAC 片号 1/2，[23:16] 1 发送、2 接收、3 首字节、4 高字节、5 低字节。
 * [15:0] 发送/接收失败为 HAL 错误位，否则高 8 位为期望值，低 8 位为读回值。 */
uint32_t LightDac_LastError(void);
/* [15:8] 失败时已尝试的次数，[7:0] 片内通道 1～4，整片接收失败时为 0。 */
uint16_t LightDac_LastDetail(void);

#endif
