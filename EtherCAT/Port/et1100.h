/* STM32F407VGT6 通过七根信号线接入 DPORT_ECAT_V2.0 的 ET1100 SPI PDI。 */
#ifndef LIGHT_ET1100_PORT_H
#define LIGHT_ET1100_PORT_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 端口层首个故障，可通过调试器查看。与 EtherCAT 的 AL 状态码、光源应用故障码分开。 */
typedef enum
{
    ESC_PORT_OK = 0,
    ESC_PORT_EEPROM_TIMEOUT,
    ESC_PORT_EEPROM_LOST,
    ESC_PORT_SPI_CONFIG,
    ESC_PORT_SPI_TIMEOUT,
    ESC_PORT_SPI_HARDWARE,
    ESC_PORT_SPI_STATUS,
    ESC_PORT_IDENTIFICATION,
    ESC_PORT_PDI_CONFIG,
    ESC_PORT_DC_CONFIG,
    ESC_PORT_EVENT_MASK,
    ESC_PORT_INVALID_ACCESS,
    ESC_PORT_REENTRY,
    ESC_PORT_ABORTED
} EscPortError;

/* GPIO、SPI1、TIM2 初始化完成后调用 Init，暂不启动 TIM2_CH1 捕获。
 * 主循环反复调用 Ready 推进探测，返回 false 时用 Failed 区分等待与故障。
 * 端口不会写入 SII。故障锁存后，需在禁光状态下排除原因并重新初始化。 */
void EscPort_Init(void);
bool EscPort_Ready(void);
bool EscPort_Failed(void);
EscPortError EscPort_LastError(void);
void EscPort_Abort(void);
/* Ready 成功后读取实际 SYNC0 极性，true 为上升沿，false 为下降沿。 */
bool EscPort_SyncRising(void);
/* 仅主循环可调用。成功时写入 ESC 的 64 位 DC 系统时间，单位 ns。 */
bool EscPort_ReadDcTime(uint64_t *ns);

/* EXTI1 只调用 IrqLatch 记录下降沿。主循环调用 IrqPending 时也检查 PA1 电平，
 * 即使进入轮询前 IRQ 已经拉低，仍能发现待处理事件。 */
void EscPort_IrqLatch(void);
bool EscPort_IrqPending(void);

#ifdef __cplusplus
}
#endif
#endif
