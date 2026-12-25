#ifndef LIGHT_SSC_CONFIG_H
#define LIGHT_SSC_CONFIG_H

/* Tools/import_ssc.py 在 ET9300 默认宏之前引入本文件。
 * SSC 数据结构按 2 字节对齐，避免在此后包含 HAL 头文件以免改变外设布局。 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#pragma pack(2)

/* F407 处理器为 32 位，ET1100 的 SPI 接口仍支持按字节读写。 */
#define CONTROLLER_16BIT 0
#define CONTROLLER_32BIT 1
#define _PIC24 0
#define EL9800_HW 0
#define ESC_16BIT_ACCESS 0
#define ESC_32BIT_ACCESS 0
#define MBX_16BIT_ACCESS 0
#define OBJ_DWORD_ALIGN 0
#define OBJ_WORD_ALIGN 1
#define MAKE_HUGE_PTR
#define INT8 int8_t
#define UINT32 uint32_t
#define INT32 int32_t
#define UINT64 uint64_t
#define INT64 int64_t

/* 使用 SSC 的应用回调入口，main、定时和事件调度由本工程提供。 */
#define EL9800_APPLICATION 0
#define SAMPLE_APPLICATION 1
#define USE_DEFAULT_MAIN 0
#define AL_EVENT_ENABLED 1
#define ECAT_TIMER_INT 1
#define DC_SUPPORTED 1
#define UC_SET_ECAT_LED 0
#define COE_SUPPORTED 1
#define COMPLETE_ACCESS_SUPPORTED 0
#define SEGMENTED_SDO_SUPPORTED 1
#define ESC_SM_WD_SUPPORTED 1

/* 仅供实验的设备身份。正式发布前改用已授权的厂商号，
 * 并保证固件、ESI 和模块 EEPROM 内的 SII 三者一致。 */
#define VENDOR_ID 0xFFFFFFFEUL
#define PRODUCT_CODE 0x4C495447UL
#define REVISION_NUMBER 0x00020000UL
#define SERIAL_NUMBER 0UL
#define DEVICE_PROFILE_TYPE 0UL
#define DEVICE_NAME "LustageLight"
#define DEVICE_NAME_LEN 12
#define DEVICE_HW_VERSION "V2.0"
#define DEVICE_HW_VERSION_LEN 4
#define DEVICE_SW_VERSION "0.20"
#define DEVICE_SW_VERSION_LEN 4

/* 下行 16 B、上行 4 B。周期与标称输出延迟的单位均为 ns。 */
#define MAX_PD_OUTPUT_SIZE 16
#define MAX_PD_INPUT_SIZE 4
#define MIN_PD_CYCLE_TIME 4000000UL
#define MAX_PD_CYCLE_TIME 4000000UL
#define PD_OUTPUT_DELAY_TIME 20000UL
#endif
