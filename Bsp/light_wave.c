#include "light_wave.h"
#include <string.h>

/* 中心区六色对应八条支路。B 同时控制 PD10 和 PD15，W 同时控制 PD11 和 PD12。 */
static const uint32_t pins[LIGHT_CHANNELS] = {
    0x0100UL, 0x0200UL, 0x8400UL, 0x1800UL, 0x2000UL, 0x4000UL
};

uint16_t LightWave_Time(uint16_t duty)
{
    /* 乘完再四舍五入。4 ms 帧仅有 4001 种总时长，输入码 1～8 仍会取整为零。 */
    return (uint16_t)(((uint32_t)duty * LIGHT_FRAME_US + 32767U) / 65535U);
}

/* 只在本帧内分配余数，保证连续切换场景时各帧光量指令互不影响。
 * BSRR 低 16 位置位、高 16 位复位。同一时刻的多色边沿合并为一次写入，零字保持电平。 */
void LightWave_Build(uint32_t words[LIGHT_WAVE_WORDS],
                     const uint16_t duty[LIGHT_CHANNELS])
{
    const unsigned lastEdge = LIGHT_PWM_PERIOD_US - LIGHT_PWM_TAIL_US;
    unsigned ch;
    memset(words, 0, LIGHT_FRAME_US * sizeof(words[0]));
    for (ch = 0; ch < LIGHT_CHANNELS; ++ch) {
        const uint32_t on = pins[ch];
        const uint32_t off = on << 16;
        const unsigned total = LightWave_Time(duty[ch]);
        unsigned residue = LIGHT_PWM_PERIODS / 2U;
        unsigned period;
        for (period = 0; period < LIGHT_PWM_PERIODS; ++period) {
            uint32_t *p = words + period * LIGHT_PWM_PERIOD_US;
            unsigned width;
            /* 余数从半个除数开始，累计脉宽就近取整。八段宽度相差至多 1 µs，和为 total。 */
            residue += total;
            width = residue / LIGHT_PWM_PERIODS;
            residue %= LIGHT_PWM_PERIODS;
            p[0] |= (width == 0U) ? off : on;
            if (width > 0U && width <= lastEdge) {
                p[width] |= off;
            } else if (width > lastEdge && width < LIGHT_PWM_PERIOD_US) {
                /* 接近满开时将短关断区间整体前移 32 µs，保留原关断时长。
                 * 这样帧尾可停 DMA 并重装，GPIO 在此期间保持最后的电平。 */
                p[width - LIGHT_PWM_TAIL_US] |= off;
                p[lastEdge] |= on;
            }
        }
    }
    words[LIGHT_FRAME_US] = LIGHT_CENTER_RESET;
}
