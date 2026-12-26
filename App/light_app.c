/* 光源状态机。主循环接收第 k+1 周期的指令并准备备用波形，
 * TIM2 在对应的 SYNC0 沿提交。耗时的 SPI、I²C 和波形计算留在主循环。
 * 与捕获中断共享的数据须在短临界区内一起更新。 */
#include "light_app.h"
#include "light_aux.h"
#include "light_dac.h"
#include "light_pwm.h"
#include <string.h>

#define PERIOD_TOLERANCE  840UL    /* 捕获间隔允许偏差 ±10 μs，包含本地晶振误差 */
#define SYNC_TIMEOUT      378000UL /* 4.5 ms 无沿视为失步，DMA 另有帧末关断 */
#define PHASE_TOLERANCE   100000UL /* 估算同步沿距 DC 周期边界的容差，单位 ns */
#define LOCK_EDGES        3U

static LightSettings cfg;
static LightRx prepared;
static volatile struct {
    LightDiagnostics diag;
    uint32_t capture, verified;   /* 最近的 CCR1 值、最近通过 DC 校验的捕获序号 */
    uint16_t applied;
    uint8_t streak;
    bool dc, haveEdge, op, offSeen, resetHigh;
    bool pending, active, invalid, missed; /* 待提交、已运行、非法指令、错过截止 */
} s;

static void increment(volatile uint32_t *n)
{
    if (*n != UINT32_MAX) ++*n;
}

/* 由最高优先级的捕获中断或已持锁的调用者执行，同时撤销当前和下一帧。 */
static void cancel(void)
{
    s.active = false;
    s.pending = false;
    LightPwm_Off();
}

/* 一次故障只记录首个原因，避免后续失步或重复轮询覆盖根因、重复计数。 */
static void trip(LightFault fault)
{
    if (s.diag.fault == LIGHT_OK) {
        s.diag.fault = (uint16_t)fault;
        switch (fault) {
        case LIGHT_LATE:    increment(&s.diag.misses); s.missed = true; break;
        case LIGHT_INVALID: increment(&s.diag.rejected); s.invalid = true; break;
        case LIGHT_SYNC:    increment(&s.diag.lostSync); break;
        case LIGHT_COMMS:   increment(&s.diag.communication); break;
        default: break;
        }
    }
    s.offSeen = false;
    cancel();
}

static void unlockDc(void)
{
    s.streak = 0;
    s.haveEdge = false;
    if (s.active || s.pending) trip(LIGHT_SYNC);
}

static bool synchronized(void)
{
    return s.dc && s.streak >= LOCK_EDGES;
}

/* 每次进入 OP 或复位后必须先收到禁光帧，防止重连后沿用旧的使能命令。 */
static bool ready(void)
{
    return s.op && s.offSeen && s.diag.fault == LIGHT_OK &&
           cfg.configured && cfg.lampId != 0U && synchronized();
}

void Light_Init(void)
{
    memset((void *)&s, 0, sizeof(s));
    LightPwm_Init();
    LightDac_Init();
    LightAux_Init();
    Light_NewSession();
}

void Light_NewSession(void)
{
    uint32_t key = Light_Lock();
    cancel();
    s.op = s.offSeen = s.resetHigh = s.dc = false;
    unlockDc();
    /* 清除会话配置，保留首故障及上电以来的累计计数。 */
    memset(&cfg, 0, sizeof(cfg));
    cfg.ledPeriod = 500U;
    cfg.display = true;
    Light_Unlock(key);
    LightAux_Set(0U, true, 0U, cfg.ledPeriod, false);
}

const LightSettings *Light_Settings(void)
{
    return &cfg;
}

void Light_SetAux(bool display, uint8_t ledMode, uint16_t period, bool fan)
{
    cfg.display = display;
    cfg.ledMode = ledMode;
    cfg.ledPeriod = period;
    cfg.fan = fan;
    LightAux_Set(cfg.lampId, display, ledMode, period, fan);
}

void Light_SetId(uint16_t id)
{
    if (s.op || id > LIGHT_MAX_ID) return;
    /* 改号会改变主站选取的 HDR 分区，旧电流档需重新确认。 */
    if (id != cfg.lampId) cfg.configured = false;
    cfg.lampId = id;
    LightAux_Set(id, cfg.display, cfg.ledMode, cfg.ledPeriod, cfg.fan);
}

bool Light_Configure(uint8_t mode, const uint16_t ma[6])
{
    uint16_t code[6];
    uint32_t key;
    if (s.op || cfg.lampId == 0U || mode > 1U ||
        (mode == 0U && (ma[3] || ma[4] || ma[5])) ||
        !LightDac_Encode(ma, code)) return false;

    /* PRE-OP 禁光后只配置有非零电流通道的 DAC。I²C 读写期间保持中断开放，
     * 所需芯片均写入并读回成功后，才允许主站使用这一组电流设定。 */
    cfg.configured = false;
    LightPwm_Off();
    if (LightPwm_Failed()) {
        key = Light_Lock();
        trip(LIGHT_TIMING);
        Light_Unlock(key);
        return false;
    }
    if (!LightDac_Set(ma)) {
        key = Light_Lock();
        trip(LIGHT_DAC);
        Light_Unlock(key);
        return false;
    }
    memcpy(cfg.ma, ma, sizeof(cfg.ma));
    cfg.mode = mode;
    cfg.configured = true;
    return true;
}

void Light_SetOperational(bool active)
{
    uint32_t key = Light_Lock();
    /* 正常停机应先发禁光帧。仍有输出或待提交帧时退出 OP，按通信异常处理。 */
    if (!active && (s.active || s.pending)) trip(LIGHT_COMMS);
    else cancel();
    s.op = active;
    s.offSeen = s.resetHigh = false;
    Light_Unlock(key);
}

void Light_SetDc(bool active)
{
    uint32_t key = Light_Lock();
    s.dc = active;
    unlockDc();
    Light_Unlock(key);
}

void Light_LinkFault(void)
{
    uint32_t key = Light_Lock();
    s.op = s.dc = false;
    trip(LIGHT_COMMS);
    unlockDc();
    Light_Unlock(key);
}

void Light_Poll(void)
{
    uint32_t key = Light_Lock();
    if (LightPwm_Failed()) trip(LIGHT_TIMING);
    Light_Unlock(key);
    LightAux_Poll();
}

/* TIM2 最高优先级中断。用无符号差处理计数器回绕。
 * 若上一个沿还没得到 DC 时间校验，或有沿被覆盖，就重新建立同步。 */
void Light_OnSync(uint32_t capture, bool overcapture)
{
    uint32_t delta;
    if (!s.dc) return;
    delta = capture - s.capture;
    if (overcapture || (s.haveEdge &&
        (delta < LIGHT_DC_TICKS - PERIOD_TOLERANCE ||
         delta > LIGHT_DC_TICKS + PERIOD_TOLERANCE ||
         s.verified != s.diag.edgeCount))) {
        unlockDc();
    }
    s.capture = capture;
    s.haveEdge = true;
    ++s.diag.edgeCount;
    ++s.diag.cycle;
    /* 空闲时允许无配方。运行后每个周期都必须有新配方，静态光场也一样。 */
    if (!s.pending && !s.active) return;
    if (!ready()) trip(LIGHT_SYNC);
    else if (!s.pending || prepared.target != s.diag.cycle) trip(LIGHT_LATE);
    else if (!LightPwm_Commit()) trip(LIGHT_TIMING);
    else {
        s.active = true;
        s.pending = false;
        s.applied = s.diag.cycle;
    }
}

uint32_t Light_EdgeCount(void)
{
    return s.diag.edgeCount;
}

void Light_OnTick(void)
{
    uint32_t key = Light_Lock();
    if (s.haveEdge && Light_Ticks() - s.capture > SYNC_TIMEOUT) unlockDc();
    Light_Unlock(key);
}

/* 主站以 DC 零相位作为公共周期起点。sampleTick 取自发起 SPI 读取之前。
 * 用 TIM2 的 84 个计数折合 1000 ns，扣除捕获到采样的间隔，
 * 再取最近的 4 ms 边界，避免直接用主循环的执行时刻作为同步沿。 */
void Light_Anchor(uint32_t edge, uint64_t dcNs, uint32_t sampleTick)
{
    uint32_t elapsed = sampleTick - s.capture;
    uint64_t edgeNs;
    uint32_t phase, key;
    uint16_t cycle;
    if (!s.haveEdge || edge != s.diag.edgeCount || elapsed >= LIGHT_DC_TICKS) return;
    edgeNs = dcNs - ((uint64_t)elapsed * 1000U) / 84U;
    phase = (uint32_t)(edgeNs % LIGHT_CYCLE_NS);
    cycle = (uint16_t)((edgeNs + LIGHT_CYCLE_NS / 2U) / LIGHT_CYCLE_NS);

    key = Light_Lock();
    /* 计算期间仍可发生中断。只接收当前沿的第一个有效样本，
     * 相位靠近 0 或接近一个周期的末端，都可能属于同一个边界。 */
    if (s.haveEdge && edge == s.diag.edgeCount && s.verified != edge) {
        if ((phase > PHASE_TOLERANCE && phase < LIGHT_CYCLE_NS - PHASE_TOLERANCE) ||
            (s.streak && cycle != s.diag.cycle)) {
            unlockDc();
        } else {
            s.diag.cycle = cycle;
            s.verified = edge;
            if (s.streak < LOCK_EDGES) ++s.streak;
        }
    }
    Light_Unlock(key);
}

/* 主站逐项编辑电流时先撤销配置许可，中途断开也不能重新启用旧配方。 */
void Light_Invalidate(void)
{
    if (!s.op) cfg.configured = false;
}

void Light_Receive(const LightRx *rx)
{
    unsigned i;
    bool built;
    uint32_t epoch;
    uint32_t key = Light_Lock();
    if (!s.op) goto done;
    /* 禁光立即生效，不检查目标号。同步黑场则使用使能命令加六路零占空比。 */
    if (rx->control == 0U) {
        cancel();
        s.offSeen = true;
        s.resetHigh = false;
        goto done;
    }
    /* 复位握手为 0 → 2 → 0。只认首次复位请求，清故障后仍须再次禁光。 */
    if (rx->control == 2U) {
        if (!s.resetHigh && s.offSeen && !s.pending && !s.active &&
            synchronized() && cfg.configured) {
            s.diag.fault = LIGHT_OK;
            s.missed = s.invalid = false;
        } else if (s.active || s.pending) {
            trip(LIGHT_INVALID);
        }
        s.offSeen = false;
        s.resetHigh = true;
        goto done;
    }
    if (rx->control != 1U) {
        trip(LIGHT_INVALID);
        goto done;
    }
    if (!ready()) {
        trip(!cfg.configured ? LIGHT_CONFIG :
             (!synchronized() ? LIGHT_SYNC : LIGHT_INVALID));
        goto done;
    }
    /* 只保留下一周期的指令。截为 16 位可使 65535 → 0 正常衔接。 */
    if (rx->target != (uint16_t)(s.diag.cycle + 1U)) {
        trip(LIGHT_LATE);
        goto done;
    }
    /* 同一周期允许原样重发，内容冲突时拒绝覆盖已经准备好的波形。 */
    if (s.pending) {
        if (memcmp(rx, &prepared, sizeof(prepared)) != 0) trip(LIGHT_INVALID);
        goto done;
    }
    for (i = 0; i < 6U; ++i) {
        if (rx->duty[i] && (!cfg.ma[i] || (cfg.mode == 0U && i >= 3U))) {
            trip(LIGHT_INVALID);
            goto done;
        }
    }
    if (Light_Ticks() - s.capture >= LIGHT_DC_TICKS - LIGHT_GUARD_TICKS) {
        trip(LIGHT_LATE);
        goto done;
    }
    /* 生成波形时释放锁，让同步沿能按时进入中断。重新加锁后校验捕获序号
     * 和剩余时间，避免将跨越同步沿的计算结果发布到下一帧。 */
    epoch = s.diag.edgeCount;
    Light_Unlock(key);
    built = LightPwm_Prepare(rx->duty);
    key = Light_Lock();
    if (!ready() || epoch != s.diag.edgeCount ||
        Light_Ticks() - s.capture >= LIGHT_DC_TICKS - LIGHT_GUARD_TICKS) {
        trip(LIGHT_LATE);
    } else if (!built) {
        trip(LIGHT_TIMING);
    } else {
        prepared = *rx;
        s.pending = true;
    }
done:
    Light_Unlock(key);
}

LightTx Light_Feedback(void)
{
    LightTx out;
    uint32_t key = Light_Lock();
    /* 0x6000:01 的位 0～3 依次为就绪、同步、运行、周期号有效。
     * 位 5/6/7/9 分别为故障、错过截止、风扇命令、非法指令。位 4 和 8 保留。 */
    out.status = (uint16_t)((ready() ? 1U : 0U) |
                 (synchronized() ? 2U : 0U) |
                 (s.active ? 12U : 0U) |
                 (s.diag.fault ? 32U : 0U) |
                 (s.missed ? 64U : 0U) |
                 (cfg.fan ? 128U : 0U) |
                 (s.invalid ? 512U : 0U));
    out.applied = s.applied;
    Light_Unlock(key);
    return out;
}

LightDiagnostics Light_Diagnostics(void)
{
    LightDiagnostics out;
    uint32_t key = Light_Lock();
    out = s.diag;
    Light_Unlock(key);
    return out;
}
