/* Exercise the actual App/light_app.c without HAL, SOEM or SSC. */
#include "light_app.h"
#include "light_aux.h"
#include "light_dac.h"
#include "light_pwm.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

enum {
    READY = 1U, SYNC = 2U, ENABLED = 4U, VALID = 8U, FAULT = 32U,
    MISSED = 64U, FAN = 128U, INVALID = 512U
};
enum Event { NONE, CROSS_EDGE, LOSE_LINK, STOP_SYNC, DELAY };
static const uint16_t rgb[6] = {100, 800, 1200, 0, 0, 0};
static const uint16_t six[6] = {100, 800, 1200, 125, 150, 175};
static const LightRx off = {0, 0, {0}};
static const LightRx reset = {2, 0, {0}};
static const uint32_t cutoff = LIGHT_DC_TICKS - LIGHT_GUARD_TICKS;

static struct {
    uint64_t cycle;
    uint32_t capture, now, lock, builds, commits;
    uint16_t staging[6], live[6], id;
    bool prepared, output, dmaError, denyDac, denyPrepare, denyCommit;
    bool display, fan;
    enum Event event;
} hw;

uint32_t Light_Lock(void) { return hw.lock++; }
void Light_Unlock(uint32_t key)
{
    assert(hw.lock == key + 1U);
    hw.lock = key;
}
uint32_t Light_Ticks(void) { return hw.now; }
uint32_t Light_UidWord(unsigned n) { return 0xDEAD0000U + n; }
void LightAux_Init(void) {}
void LightAux_Set(uint16_t id, bool display, uint8_t mode, uint16_t period, bool fan)
{
    (void)mode;
    (void)period;
    hw.id = id;
    hw.display = display;
    hw.fan = fan;
}
void LightAux_Poll(void) { assert(!hw.lock); }
void LightDac_Init(void) {}
bool LightDac_Encode(const uint16_t ma[6], uint16_t code[6])
{
    unsigned i;
    for (i = 0; i < 6; ++i) {
        if (ma[i] != 0U && (ma[i] < (i < 3 ? 100U : 110U) || ma[i] > 1400U)) {
            return false;
        }
        code[i] = ma[i];
    }
    return true;
}
bool LightDac_Set(const uint16_t ma[6])
{
    (void)ma;
    assert(!hw.lock && !hw.output && !hw.prepared);
    return !hw.denyDac;
}
void LightPwm_Init(void) {}
void LightPwm_Off(void)
{
    hw.prepared = hw.output = hw.dmaError = false;
    memset(hw.live, 0, sizeof(hw.live));
}
bool LightPwm_Failed(void) { return hw.dmaError; }

static void capture(uint32_t ticks, bool overrun)
{
    ++hw.cycle;
    hw.capture += ticks;
    hw.now = hw.capture;
    Light_OnSync(hw.capture, overrun);
}

bool LightPwm_Prepare(const uint16_t duty[6])
{
    enum Event event = hw.event;
    assert(!hw.lock && !hw.prepared);
    ++hw.builds;
    hw.event = NONE;
    if (hw.denyPrepare) return false;
    if (event == CROSS_EDGE) capture(LIGHT_DC_TICKS, false);
    if (event == LOSE_LINK) Light_LinkFault();
    if (event == STOP_SYNC) {
        hw.now = hw.capture + 378001U;
        Light_OnTick();
    }
    if (event == DELAY) hw.now = hw.capture + cutoff;
    /* Deliberately return success even if an IRQ invalidated this build.
     * The application must recheck the epoch and cancel the stale result. */
    memcpy(hw.staging, duty, sizeof(hw.staging));
    hw.prepared = true;
    return true;
}

bool LightPwm_Commit(void)
{
    assert(hw.prepared);
    if (hw.denyCommit) return false;
    ++hw.commits;
    memcpy(hw.live, hw.staging, sizeof(hw.live));
    hw.prepared = false;
    hw.output = true;
    return true;
}

static uint16_t status(void)
{
    LightTx tx = Light_Feedback();
    assert(hw.lock == 0U);
    assert((tx.status & ~(READY|SYNC|ENABLED|VALID|FAULT|MISSED|FAN|INVALID)) == 0U);
    assert((tx.status & (ENABLED|VALID)) == (hw.output ? (ENABLED|VALID) : 0U));
    return tx.status;
}

static void dark(LightFault why)
{
    assert(!hw.output && !hw.prepared && hw.lock == 0U);
    assert(Light_Diagnostics().fault == why);
    assert((status() & FAULT) == (why == LIGHT_OK ? 0U : FAULT));
    if (why != LIGHT_OK) assert(!(status() & READY));
}

static void anchor(int32_t phaseNs)
{
    const uint32_t elapsed = 84U * 200U;
    uint64_t dc = hw.cycle * LIGHT_CYCLE_NS + 200000U + phaseNs;
    hw.now = hw.capture + elapsed;
    Light_Anchor(Light_EdgeCount(), dc, hw.now);
}

static void step(void)
{
    capture(LIGHT_DC_TICKS, false);
    anchor(0);
}

static void start(uint8_t mode)
{
    memset(&hw, 0, sizeof(hw));
    Light_Init();
    Light_SetId(480U);
    assert(Light_Configure(mode, mode ? six : rgb));
    Light_SetDc(true);
    Light_SetOperational(true);
    hw.cycle = 65531U;
    hw.capture = UINT32_MAX - 4U*LIGHT_DC_TICKS - 100U;
}

static void locked(uint8_t mode)
{
    unsigned i;
    start(mode);
    for (i = 0; i < 3; ++i) {
        step();
        assert(Light_Diagnostics().cycle == (uint16_t)hw.cycle);
        assert(status() == (i < 2U ? 0U : SYNC));
    }
    Light_Receive(&off);
    assert(status() == (READY|SYNC));
}

static LightRx next(void)
{
    LightRx rx = {1U, (uint16_t)(hw.cycle + 1U), {65535U, 7U, 60000U, 0, 0, 0}};
    return rx;
}

static void expectLive(const LightRx *rx)
{
    assert((status() & (READY|SYNC|ENABLED|VALID)) == (READY|SYNC|ENABLED|VALID));
    assert(Light_Feedback().applied == rx->target);
    assert(memcmp(hw.live, rx->duty, sizeof(hw.live)) == 0);
}

static void play(void)
{
    LightRx rx = next();
    Light_Receive(&rx);
    assert(hw.prepared);
    step();
    expectLive(&rx);
}

static void recover(void)
{
    Light_Receive(&off);
    Light_Receive(&reset);
    dark(LIGHT_OK);
    assert(!(status() & READY));
    Light_Receive(&off);
    assert(status() == (SYNC|READY));
}

static void testConfiguration(void)
{
    uint16_t invalid[6] = {99,0,0,0,0,0};
    LightRx rx;
    memset(&hw, 0, sizeof(hw));
    Light_Init();
    assert(!Light_Settings()->configured && !Light_Settings()->lampId);
    assert(!Light_Configure(0, rgb));
    Light_SetId(777);
    assert(!hw.id);
    Light_SetId(480);
    assert(hw.id == 480);
    assert(!Light_Configure(2, rgb) && !Light_Configure(0, six));
    assert(!Light_Configure(0, invalid));
    assert(Light_Configure(0, rgb));
    Light_SetId(776);
    assert(!Light_Settings()->configured);
    assert(Light_Configure(0, rgb));
    Light_Invalidate();
    assert(!Light_Settings()->configured);
    hw.denyDac = true;
    assert(!Light_Configure(0, rgb));
    dark(LIGHT_DAC);
    assert(!Light_Settings()->configured && Light_Settings()->lampId == 776U);
    hw.denyDac = false;
    assert(Light_Configure(0, rgb) && Light_Settings()->configured);
    dark(LIGHT_DAC); /* retry updates the settings, never clears the interlock */
    Light_SetDc(true);
    Light_SetOperational(true);
    step();
    step();
    step();
    Light_Receive(&off);
    assert(status() == (SYNC|FAULT));
    recover();
    assert(!hw.commits && !hw.output && !hw.prepared);

    locked(1);
    Light_SetId(777);
    Light_SetId(22);
    assert(!Light_Configure(0, rgb));
    assert(hw.id == 480U && Light_Settings()->lampId == 480U);
    Light_SetAux(false, 1, 200, true);
    assert((status() & FAN) && hw.fan && !hw.display && hw.id == 480);
    rx = next();
    memcpy(rx.duty, six, sizeof(six));
    Light_Receive(&rx);
    step();
    expectLive(&rx);
    Light_NewSession();
    dark(LIGHT_OK);
    assert(!Light_Settings()->configured && !hw.id && status() == 0U);
    Light_Receive(&rx);
    assert(!hw.prepared);
}

static void testCycles(void)
{
    unsigned i;
    LightRx rx;
    locked(0);
    assert(Light_Diagnostics().cycle == 65534U);
    rx = next();
    Light_Receive(&rx);
    Light_Receive(&rx);
    assert(hw.builds == 1U && hw.prepared && !hw.output);
    step();
    expectLive(&rx);
    assert(Light_Feedback().applied == 65535U);
    assert(hw.now < hw.capture); /* DC sample crosses timer wrap. */
    rx = next();
    memset(rx.duty, 0, sizeof(rx.duty));
    Light_Receive(&rx);
    assert(Light_Feedback().applied == 65535U);
    step();
    expectLive(&rx);
    assert(Light_Feedback().applied == 0U);
    for (i = 0; i < 65540U; ++i) play();
    assert(hw.commits == 65542U && hw.builds == hw.commits);
    rx = next();
    Light_Receive(&rx);
    rx.control = 0U;
    Light_Receive(&rx);
    dark(LIGHT_OK);
    step();
    dark(LIGHT_OK);
    assert(hw.commits == 65542U);
}

static void testInvalid(void)
{
    LightRx rx;
    uint16_t ctrl[] = {3,4,0x8000,65535};
    unsigned i;
    locked(0);
    rx = next();
    Light_Receive(&rx);
    ++rx.duty[1];
    Light_Receive(&rx);
    dark(LIGHT_INVALID);
    assert((status() & INVALID) && Light_Diagnostics().rejected == 1U);
    Light_Receive(&reset); /* no preceding OFF */
    dark(LIGHT_INVALID);
    recover();
    for (i = 0; i < sizeof(ctrl)/sizeof(ctrl[0]); ++i) {
        rx = next();
        rx.control = ctrl[i];
        Light_Receive(&rx);
        dark(LIGHT_INVALID);
        recover();
    }
    assert(Light_Diagnostics().rejected == 5U);
    for (i = 3; i < 6; ++i) {
        rx = next();
        rx.duty[i] = 1U;
        Light_Receive(&rx);
        dark(LIGHT_INVALID);
        recover();
    }
    play();
    Light_Receive(&reset);
    dark(LIGHT_INVALID);
    recover();
    play();
    Light_SetOperational(false);
    dark(LIGHT_COMMS);
    assert(Light_Diagnostics().communication == 1U);
}

static void testDeadlines(void)
{
    LightRx rx;
    locked(0);
    rx = next();
    hw.now = hw.capture + cutoff - 1U;
    Light_Receive(&rx);
    step();
    expectLive(&rx);
    rx = next();
    hw.now = hw.capture + cutoff;
    Light_Receive(&rx);
    dark(LIGHT_LATE);
    assert(hw.builds == 1U && (status() & MISSED));
    step();
    recover();
    rx = next();
    --rx.target;
    Light_Receive(&rx); /* stale */
    dark(LIGHT_LATE);
    recover();
    rx.target += 2U;
    Light_Receive(&rx); /* two cycles ahead */
    dark(LIGHT_LATE);
    recover();
    play();
    step();             /* no PDO for this edge */
    dark(LIGHT_LATE);
    assert(Light_Diagnostics().misses == 4U);
    Light_LinkFault();
    dark(LIGHT_LATE);   /* first failure retains precedence */
}

static void testClock(void)
{
    LightRx rx;
    start(0);
    step();
    anchor(0);
    anchor(0);
    assert(!(status() & SYNC)); /* one anchor per edge */
    Light_Receive(&off);
    rx = next();
    Light_Receive(&rx);
    dark(LIGHT_SYNC);

    start(0);
    capture(LIGHT_DC_TICKS, false);
    anchor(100000);
    capture(LIGHT_DC_TICKS + 840U, false);
    anchor(-100000);
    capture(LIGHT_DC_TICKS - 840U, false);
    anchor(0);
    assert(status() & SYNC);
    Light_Receive(&off);
    play();
    capture(LIGHT_DC_TICKS + 841U, false);
    dark(LIGHT_SYNC);
    assert(!(status() & SYNC) && Light_Diagnostics().lostSync == 1U);

    locked(0);
    rx = next();
    Light_Receive(&rx);
    capture(LIGHT_DC_TICKS, true);
    dark(LIGHT_SYNC);
    assert(!hw.commits);

    locked(0);
    rx = next();
    Light_Receive(&rx);
    capture(LIGHT_DC_TICKS, false);
    anchor(100001);
    dark(LIGHT_SYNC);

    locked(0);
    rx = next();
    Light_Receive(&rx);
    capture(LIGHT_DC_TICKS, false);
    anchor(4000000); /* correct phase modulo P, wrong absolute epoch */
    dark(LIGHT_SYNC);

    locked(0);
    rx = next();
    Light_Receive(&rx);
    capture(LIGHT_DC_TICKS, false);
    Light_Anchor(Light_EdgeCount()-1U, hw.cycle*LIGHT_CYCLE_NS, hw.capture);
    Light_Anchor(Light_EdgeCount(), hw.cycle*LIGHT_CYCLE_NS,
                 hw.capture + LIGHT_DC_TICKS);
    capture(LIGHT_DC_TICKS, false); /* preceding edge not verified */
    dark(LIGHT_SYNC);

    locked(0);
    play();
    hw.now = hw.capture + 378001U;
    Light_OnTick();
    dark(LIGHT_SYNC);
    assert(!(status() & SYNC));
}

static void testInterrupted(void)
{
    LightRx rx;
    enum Event e;
    for (e = CROSS_EDGE; e <= DELAY; ++e) {
        locked(0);
        rx = next();
        hw.event = e;
        Light_Receive(&rx);
        dark(e == LOSE_LINK ? LIGHT_COMMS : LIGHT_LATE);
        assert(hw.builds == 1U && hw.commits == 0U);
        step();
        assert(!hw.prepared && !hw.output && !hw.commits);
    }
    locked(0);
    play();
    rx = next();
    hw.event = CROSS_EDGE;
    Light_Receive(&rx);
    dark(LIGHT_LATE);
    assert(hw.commits == 1U && Light_Diagnostics().misses == 1U);
    locked(0);
    hw.denyPrepare = true;
    rx = next();
    Light_Receive(&rx);
    dark(LIGHT_TIMING);
    locked(0);
    hw.denyCommit = true;
    rx = next();
    Light_Receive(&rx);
    step();
    dark(LIGHT_TIMING);
    locked(0);
    play();
    hw.dmaError = true;
    Light_Poll();
    dark(LIGHT_TIMING);
}

int main(void)
{
    assert(sizeof(LightRx) == 16 && sizeof(LightTx) == 4);
    assert(LIGHT_DC_TICKS == 336000U && LIGHT_GUARD_TICKS == 42000U);
    testConfiguration();
    testCycles();
    testInvalid();
    testDeadlines();
    testClock();
    testInterrupted();
    puts("PASS  application: 3-anchor DC lock, 65542 commits, wrap, shutdown, faults, 0-2-0 reset, ISR races");
    return 0;
}
