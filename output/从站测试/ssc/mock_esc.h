#ifndef MOCK_ESC_H
#define MOCK_ESC_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

enum {
    AL_CONTROL = 0x0120, AL_STATUS = 0x0130, AL_CODE = 0x0134,
    AL_MASK = 0x0204, AL_EVENT = 0x0220, WD_STATE = 0x0440,
    SM0 = 0x0800, SM1 = 0x0808, SM2 = 0x0810, SM3 = 0x0818,
    MBX_OUT = 0x1000, MBX_IN = 0x1080, RX = 0x1100, TX = 0x1400,
    DC_ACT = 0x0981, DC_PERIOD = 0x09a0,
    INIT = 1, PREOP = 2, SAFEOP = 4, OP = 8, AL_ERROR = 16
};

extern uint8_t mem[0x3000];
extern uint64_t now_ns;
extern unsigned mask_depth, received, published, commits, dc_samples;
extern unsigned protected_writes, sync_acks, irq_events;
extern bool prepared, lit, sm_stuck, dc_read_error;
extern uint16_t actual_duty[6];

void fail_check(const char *file, int line, const char *condition);
#define CHECK(c) do { if (!(c)) fail_check(__FILE__, __LINE__, #c); } while (0)
void put16(unsigned offset, uint16_t value);
void put32(unsigned offset, uint32_t value);
uint16_t get16(unsigned offset);
uint32_t get32(unsigned offset);
void raise_event(uint16_t mask);
void setup_esc(void);
void setup_pd(void);
void inject_dac_failure(uint32_t error, uint16_t detail);

#endif
