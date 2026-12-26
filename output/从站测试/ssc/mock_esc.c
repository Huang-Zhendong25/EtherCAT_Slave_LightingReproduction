/* Host only. The test owns ESC-side bytes and the software clock.
 * All protocol decisions, including the AL status, belong to the real SSC. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "mock_esc.h"
#include "light_app.h"
#include "light_dac.h"
#include "light_aux.h"
#include "light_pwm.h"
#include "el9800hw.h"

uint8_t mem[0x3000];
uint64_t now_ns;
unsigned mask_depth, received, published, commits, dc_samples;
unsigned protected_writes, sync_acks, irq_events;
bool prepared, lit, sm_stuck, dc_read_error;
uint16_t actual_duty[6];
static uint16_t waiting_duty[6];
static unsigned lock_depth;
static uint8_t enabled;
static uint32_t next_error, last_error;
static uint16_t next_detail, last_detail;
static uint32_t base_ms;
static bool edge, failed;

uint16_t get16(unsigned p)
{
    CHECK(p + 2 <= sizeof mem);
    return (uint16_t)(mem[p] | ((uint16_t)mem[p+1] << 8));
}
uint32_t get32(unsigned p)
{
    return get16(p) | ((uint32_t)get16(p+2) << 16);
}
void put16(unsigned p, uint16_t v)
{
    CHECK(p + 2 <= sizeof mem);
    mem[p] = (uint8_t)v;
    mem[p+1] = (uint8_t)(v >> 8);
}
void put32(unsigned p, uint32_t v)
{
    put16(p, (uint16_t)v);
    put16(p+2, (uint16_t)(v >> 16));
}

void fail_check(const char *file, int line, const char *condition)
{
    fprintf(stderr, "%s:%d: %s\n  AL=%02x code=%04x ev=%04x mask=%04x "
            "ms=%llu rx=%u tx=%u commits=%u\n", file, line, condition,
            mem[AL_STATUS], get16(AL_CODE), get16(AL_EVENT), get16(AL_MASK),
            (unsigned long long)(now_ns/1000000U), received, published, commits);
    exit(1);
}

void raise_event(uint16_t mask) { put16(AL_EVENT, get16(AL_EVENT) | mask); }
static void clear_event(uint16_t mask) { put16(AL_EVENT, get16(AL_EVENT) & ~mask); }

static void sm(unsigned addr, unsigned ram, unsigned bytes, uint8_t control)
{
    put16(addr, (uint16_t)ram);
    put16(addr+2, (uint16_t)bytes);
    mem[addr+4] = control;
    mem[addr+6] = 1;
}

void setup_esc(void)
{
    mem[0] = 0x11;
    mem[4] = 8; mem[5] = 8; mem[6] = 8; mem[7] = 0x0f; mem[8] = 0x0c;
    put16(0x140, 0x0e05);
    put16(0x150, 0x4403);
    put16(0x400, 2498); /* 100 us watchdog units */
    put16(0x420, 100);  /* 10 ms, actual expiry injected by the test */
    put16(WD_STATE, 1);
    sm(SM0, MBX_OUT, 128, 0x26);
    sm(SM1, MBX_IN, 128, 0x22);
}

void setup_pd(void)
{
    sm(SM2, RX, 16, 0x64);
    sm(SM3, TX, 4, 0x20);
    mem[DC_ACT] = 3;
    put32(DC_PERIOD, LIGHT_CYCLE_NS);
}

void EscPort_Init(void) { failed = false; }
bool EscPort_Ready(void) { return !failed; }
bool EscPort_Failed(void) { return failed; }
void EscPort_Abort(void) { failed = true; }
EscPortError EscPort_LastError(void) { return failed ? ESC_PORT_ABORTED : ESC_PORT_OK; }
bool EscPort_SyncRising(void) { return false; }
void EscPort_IrqLatch(void) { edge = true; }
bool EscPort_IrqPending(void)
{
    if (mask_depth || failed) return false;
    bool result = edge || (get16(AL_EVENT) & get16(AL_MASK));
    if (result) ++irq_events;
    edge = false;
    return result;
}
bool EscPort_ReadDcTime(uint64_t *ns)
{
    if (!ns || failed || dc_read_error) return false;
    ++dc_samples;
    *ns = now_ns;
    return true;
}
void EscPort_MaskEvents(void) { ++mask_depth; }
void EscPort_UnmaskEvents(void) { CHECK(mask_depth); --mask_depth; }
UINT8 HW_Init(void) { return failed; }
void HW_Release(void) { }
UINT32 HW_GetTimer(void) { return (UINT32)(now_ns/1000000U - base_ms); }
void HW_ClearTimer(void) { base_ms = (uint32_t)(now_ns/1000000U); }
UINT16 HW_GetALEventRegister(void) { return get16(AL_EVENT); }
UINT16 HW_GetALEventRegister_Isr(void) { return get16(AL_EVENT); }

void HW_EscRead(MEM_ADDR *dst, UINT16 addr, UINT16 len)
{
    const unsigned end = (unsigned)addr + len;
    CHECK(dst && end <= sizeof mem);
    if (failed) { memset(dst, 0, len); return; }
    if (addr == 0x910) {
        put32(0x910, (uint32_t)now_ns);
        put32(0x914, (uint32_t)(now_ns >> 32));
    }
    memcpy(dst, mem+addr, len);
    if (addr == AL_CONTROL) clear_event(1);
    if (addr == 0x098e && len == 1) {
        mem[0x098e] = 0;
        ++sync_acks;
    }
    if (addr == RX) {
        clear_event(0x400);
        if (len == 16) ++received;
    }
    if (addr == MBX_OUT) clear_event(0x100);
    if (end == MBX_OUT + 128) mem[SM0+5] &= (uint8_t)~8;
}

void HW_EscWrite(MEM_ADDR *src, UINT16 addr, UINT16 len)
{
    const unsigned end = (unsigned)addr + len;
    CHECK(src && end <= sizeof mem);
    if (failed || (sm_stuck && addr == SM2+7)) return;
    if (addr == AL_MASK && mask_depth) ++protected_writes;
    memcpy(mem+addr, src, len);
    if (addr == TX) {
        clear_event(0x800);
        if (len == 4) ++published;
    }
    if (addr == MBX_IN) clear_event(0x200);
    if (end == MBX_IN + 128) mem[SM1+5] |= 8;
}

void HW_EscReadIsr(MEM_ADDR *dst, UINT16 addr, UINT16 len) { HW_EscRead(dst,addr,len); }
void HW_EscWriteIsr(MEM_ADDR *src, UINT16 addr, UINT16 len) { HW_EscWrite(src,addr,len); }

uint32_t Light_Lock(void) { return lock_depth++; }
void Light_Unlock(uint32_t saved) { CHECK(lock_depth == saved+1); lock_depth = saved; }
uint32_t Light_Ticks(void) { return (uint32_t)(now_ns*84U/1000U); }
uint32_t Light_UidWord(unsigned i) { CHECK(i<3); return 0x37A0B111U + i; }

void LightAux_Init(void) { }
void LightAux_Set(uint16_t id, bool display, uint8_t mode, uint16_t period, bool fan)
{
    (void)id; (void)display; (void)mode; (void)period; (void)fan;
}
void LightAux_Poll(void) { }
bool LightAux_Temperature(int16_t *t) { *t = 253; return true; }

void LightDac_Init(void)
{
    enabled = 0;
    next_error = last_error = 0;
    next_detail = last_detail = 0;
}
void inject_dac_failure(uint32_t error, uint16_t detail)
{
    next_error = error;
    next_detail = detail;
}
uint32_t LightDac_LastError(void) { return last_error; }
uint16_t LightDac_LastDetail(void) { return last_detail; }
bool LightDac_Encode(const uint16_t ma[6], uint16_t code[6])
{
    for (unsigned i = 0; i < 6; ++i) {
        if (ma[i] > 1400 || (ma[i] && ma[i] < (i<3 ? 100 : 110))) return false;
        code[i] = ma[i]; /* fake driver accepts the same range only */
    }
    return true;
}
bool LightDac_Set(const uint16_t ma[6])
{
    uint16_t code[6];
    CHECK(!lit);
    if (!LightDac_Encode(ma,code)) return false;
    enabled = 0;
    last_error = next_error;
    last_detail = next_detail;
    next_error = next_detail = 0;
    if (last_error) return false;
    for (unsigned i = 0; i < 6; ++i) if (ma[i]) enabled |= (uint8_t)(1U << i);
    return true;
}
uint8_t LightDac_EnabledMask(void) { return enabled; }

void LightPwm_Init(void) { LightPwm_Off(); }
bool LightPwm_Prepare(const uint16_t duty[6])
{
    if (prepared) return false;
    memcpy(waiting_duty, duty, sizeof waiting_duty);
    prepared = true;
    return true;
}
bool LightPwm_Commit(void)
{
    if (!prepared) return false;
    memcpy(actual_duty, waiting_duty, sizeof actual_duty);
    ++commits; prepared = false; lit = false;
    for (unsigned i = 0; i < 6; ++i) if (actual_duty[i]) lit = true;
    return true;
}
bool LightPwm_Failed(void) { return false; }
void LightPwm_Off(void)
{
    lit = prepared = false;
    memset(actual_duty, 0, sizeof actual_duty);
}
