#ifndef LIGHT_APP_H
#define LIGHT_APP_H
#include <stdbool.h>
#include <stdint.h>

#define LIGHT_CYCLE_NS       4000000UL
#define LIGHT_PROTOCOL       0x0200U
#define LIGHT_CALIBRATION    1UL     /* CCM 标称曲线的版本号，尚未用实测电流标定 */
#define LIGHT_MAX_ID         776U
#define LIGHT_DC_TICKS       336000UL /* TIM2 按 84 MHz 计数，4 ms 共 336000 个计数 */
#define LIGHT_GUARD_TICKS    42000UL  /* 下一同步沿前的 500 μs 留作保护时间 */

/* 从站视角的 RxPDO（0x7000）。target 是共同 DC 周期号的低 16 位。
 * 下行顺序与对象字典、ESI 固定映射一致，改布局时需同步更新三处。 */
typedef struct {
    uint16_t control, target;
    uint16_t duty[6];                 /* R、G、B、W、A、C，0～65535 对应 0～100% */
} LightRx;

/* TxPDO（0x6000）。仅 status 位 3 有效时，applied 才表示最近一次提交的周期。 */
typedef struct { uint16_t status, applied; } LightTx;

/* 0x2002:03 对外公开的故障码，5、6 预留，不能随枚举顺序重排。 */
typedef enum {
    LIGHT_OK = 0, LIGHT_COMMS = 1, LIGHT_SYNC = 2, LIGHT_LATE = 3,
    LIGHT_INVALID = 4, LIGHT_DAC = 7, LIGHT_CONFIG = 8, LIGHT_TIMING = 9
} LightFault;

typedef struct {
    uint16_t lampId;                 /* HDR 分区编号，0 表示未绑定 */
    uint16_t ma[6];                  /* 每色单支路的导通平均电流设定，单位 mA，0 禁用 */
    uint16_t ledPeriod;              /* 板载指示灯闪烁周期，单位 ms */
    uint8_t mode;                    /* 0 为 HDR 三色模式，1 为六色装调模式 */
    uint8_t ledMode;
    bool display, fan, configured;
} LightSettings;

typedef struct {
    uint32_t misses, lostSync, rejected, communication;
    uint16_t fault, cycle;
    uint32_t edgeCount;             /* 本地捕获序号，独立于会回绕的 16 位 DC 周期号 */
} LightDiagnostics;

/* 初始化及会话管理。重新建立邮箱会话时，灯号和电流档由主站重新下发。 */
void Light_Init(void);
void Light_NewSession(void);
const LightSettings *Light_Settings(void);

/* 以下配置由主循环处理，只有 PRE-OP 下的 SDO 可写。 */
void Light_SetId(uint16_t id);
void Light_Invalidate(void);
void Light_SetAux(bool display, uint8_t ledMode, uint16_t period, bool fan);
bool Light_Configure(uint8_t mode, const uint16_t ma[6]);

/* SSC 状态切换与过程数据接口。读取反馈时同时取得状态字和生效周期号。 */
void Light_SetOperational(bool active);
void Light_SetDc(bool active);
void Light_Receive(const LightRx *rx);
LightTx Light_Feedback(void);
LightDiagnostics Light_Diagnostics(void);
void Light_LinkFault(void);
void Light_Poll(void);

/* TIM2 捕获和 TIM6 超时中断不调用协议栈，也不访问 SPI。 */
void Light_OnSync(uint32_t capture, bool overcapture);
void Light_OnTick(void);

/* 主循环用捕获序号将一次 TIM2 捕获与随后读到的 ESC 64 位 DC 时间配对。 */
uint32_t Light_EdgeCount(void);
void Light_Anchor(uint32_t edge, uint64_t dcNs, uint32_t sampleTick);

/* 板级依赖由 light_runtime.c 实现，离线测试可替换为模拟时钟和临界区。 */
uint32_t Light_Lock(void);
void Light_Unlock(uint32_t key);
uint32_t Light_Ticks(void);
uint32_t Light_UidWord(unsigned word);
#endif
