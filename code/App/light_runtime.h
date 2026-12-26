#ifndef LIGHT_RUNTIME_H
#define LIGHT_RUNTIME_H

/* CubeMX 外设初始化后调用一次 Init，在主循环中持续调用 Poll。 */
void LightRuntime_Init(void);
void LightRuntime_Poll(void);

/* 仅用于致命异常，强制门控为低并使波形外设保持复位，直至重启。 */
void LightRuntime_EmergencyOff(void);

#endif
