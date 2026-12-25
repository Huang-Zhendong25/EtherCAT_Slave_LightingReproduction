#ifndef LIGHT_SSC_H
#define LIGHT_SSC_H
#include <stdbool.h>
#include <stdint.h>

/* 端口探测通过后启动一次，随后从主循环传入 TIM6 的累计毫秒数。 */
bool LightSsc_Start(void);
void LightSsc_Poll(uint32_t milliseconds);
#endif
