#ifndef LIGHT_SSC_PORT_H
#define LIGHT_SSC_PORT_H

/* 本文件只提供 F407 的时基和事件屏蔽接口。通用 ESC 访问宏及函数声明
 * 由 Tools/import_ssc.py 从授权包提取到本地的 SSC/el9800hw.h。 */
#include "et1100.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 屏蔽期间仅暂停主循环的 PDI 事件分发，不能阻塞 TIM2 捕获或丢弃 IRQ。 */
void EscPort_MaskEvents(void);
void EscPort_UnmaskEvents(void);
#define DISABLE_ESC_INT()    EscPort_MaskEvents()
#define ENABLE_ESC_INT()     EscPort_UnmaskEvents()

/* 每毫秒一个 SSC 节拍。TIM6 累计节拍，主循环补调 ECAT_CheckTimer。
 * 独立的 HW 计时接口使用 HAL 毫秒时基，不得清零用于 SYNC0 捕获的 TIM2。 */
UINT32 HW_GetTimer(void);
void HW_ClearTimer(void);
#define ECAT_TIMER_INC_P_MS  1U

#ifdef __cplusplus
}
#endif
#endif
