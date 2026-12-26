#ifndef LIGHT_WAVE_H
#define LIGHT_WAVE_H

#include <stdbool.h>
#include <stdint.h>

#define LIGHT_CHANNELS          6U
#define LIGHT_PWM_PERIOD_US     500U
#define LIGHT_PWM_PERIODS       8U
#define LIGHT_FRAME_US          (LIGHT_PWM_PERIOD_US * LIGHT_PWM_PERIODS)
#define LIGHT_WAVE_WORDS        (LIGHT_FRAME_US + 1U)
#define LIGHT_PWM_TAIL_US       32U
#define LIGHT_CENTER_PINS       0xFF00UL
#define LIGHT_CENTER_RESET      (LIGHT_CENTER_PINS << 16)

/* 将 U16 占空比换算为单帧总导通时间（µs），包括 0 和满开两个端点。 */
uint16_t LightWave_Time(uint16_t duty);
/* 按 R、G、B、W、A、C 合成每微秒一次的 BSRR 写入序列，末尾另加一个关断字。 */
void LightWave_Build(uint32_t words[LIGHT_WAVE_WORDS],
                     const uint16_t duty[LIGHT_CHANNELS]);

#endif
