/* Black-box CoE requests via SM0/SM1. Do not call application SDO hooks
 * or write SSC global state: a mapping/authentication failure must be visible. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "mock_esc.h"
#include "light_app.h"
#include "light_ssc.h"
#include "et1100.h"

static uint32_t origin_ms;
static void poll(void)
{
    Light_Poll();
    LightSsc_Poll((uint32_t)(now_ns / 1000000U) - origin_ms);
    CHECK(mask_depth == 0);
}

static void al_request(uint8_t state)
{
    put16(AL_CONTROL, state);
    raise_event(1);
    for (unsigned i = 0; i < 3; ++i) poll();
    CHECK(!(get16(AL_EVENT) & 1));
}

static void preop(void)
{
    setup_esc();
    EscPort_Init();
    CHECK(EscPort_Ready());
    Light_Init();
    CHECK(LightSsc_Start());
    poll();
    CHECK(get16(AL_STATUS) == INIT);
    al_request(PREOP);
    CHECK(get16(AL_STATUS) == PREOP && get16(AL_CODE) == 0);
    CHECK(!(mem[SM0+7] & 1) && !(mem[SM1+7] & 1));
}

/* Expedited SDO transfer. Width 0 denotes upload. An expected rejection
 * must arrive as a correctly addressed, nonzero SDO abort response. */
static uint32_t sdo(uint16_t index, uint8_t sub, unsigned width,
                    uint32_t value, unsigned expected_width, bool reject)
{
    static unsigned counter;
    counter = counter % 7U + 1U;
    CHECK(!(mem[SM1+5] & 8));
    CHECK(width == 0 || width == 1 || width == 2 || width == 4);
    memset(mem+MBX_OUT, 0, 128);
    memset(mem+MBX_IN, 0, 128);
    put16(MBX_OUT, 10);
    mem[MBX_OUT+5] = (uint8_t)((counter << 4) | 3);
    put16(MBX_OUT+6, 0x2000);
    mem[MBX_OUT+8] = width ? (uint8_t)(0x23U | ((4U-width)<<2)) : 0x40;
    put16(MBX_OUT+9, index);
    mem[MBX_OUT+11] = sub;
    put32(MBX_OUT+12, value);
    mem[SM0+5] |= 8;
    raise_event(0x100);
    for (unsigned i=0; i<32 && !(mem[SM1+5] & 8); ++i) poll();
    CHECK(!(mem[SM0+5] & 8));
    CHECK(mem[SM1+5] & 8);
    CHECK((mem[MBX_IN+5] & 0x0f) == 3);
    /* SSC V5.12 emits service 2 for an SDO abort and 3 for normal replies. */
    const unsigned service = reject ? 2 : 3;
    if ((get16(MBX_IN+6) >> 12) != service || get16(MBX_IN) != 10) {
        fprintf(stderr, "SDO %04x:%02x, response", index, sub);
        for (unsigned i=0; i<16; ++i) fprintf(stderr," %02x",mem[MBX_IN+i]);
        fprintf(stderr,"\n");
    }
    CHECK((get16(MBX_IN+6) >> 12) == service && get16(MBX_IN) == 10);
    CHECK(get16(MBX_IN+9) == index && mem[MBX_IN+11] == sub);
    const unsigned cmd = mem[MBX_IN+8];
    uint32_t data = get32(MBX_IN+12);
    if ((cmd == 0x80) != reject)
        fprintf(stderr, "SDO %04x:%02x width=%u cmd=%02x data=%08x\n",
                index, sub, width, cmd, (unsigned)data);
    if (reject) {
        CHECK(cmd == 0x80 && data != 0);
    } else if (width) {
        CHECK(cmd == 0x60);
    } else {
        CHECK((cmd & 0xf3) == 0x43);
        CHECK(4U - ((cmd >> 2) & 3U) == expected_width);
        if (expected_width < 4) data &= (1U << (8U*expected_width)) - 1U;
    }
    mem[SM1+5] &= (uint8_t)~8;
    raise_event(0x200);
    for (unsigned i=0; i<3; ++i) poll();
    CHECK(!(get16(AL_EVENT) & 0x300));
    return data;
}

#define READ(idx,sub,len)       sdo((idx),(sub),0,0,(len),false)
#define WRITE(idx,sub,len,val)  (void)sdo((idx),(sub),(len),(val),0,false)
#define DENY(idx,sub,len,val)   sdo((idx),(sub),(len),(val),0,true)

static void mapping(void)
{
    CHECK(READ(0x1018, 1, 4) == 0xfffffffeU);
    CHECK(READ(0x1018, 2, 4) == 0x4c495447U);
    CHECK(READ(0x1018, 3, 4) == 0x00020000U);
    CHECK(READ(0x1c00, 0, 1) == 4);
    for (unsigned sub=1; sub<=4; ++sub)
        CHECK(READ(0x1c00, sub, 1) == sub);
    CHECK(READ(0x1c12, 0, 1) == 1 && READ(0x1c13, 0, 1) == 1);
    CHECK(READ(0x1c12, 1, 2) == 0x1600 && READ(0x1c13, 1, 2) == 0x1a00);
    CHECK(READ(0x1600, 0, 1) == 8 && READ(0x1a00, 0, 1) == 2);
    CHECK(READ(0x7000, 0, 1) == 8 && READ(0x6000, 0, 1) == 2);
    for (unsigned sub=1; sub<=8; ++sub)
        CHECK(READ(0x1600, sub, 4) == (0x70000010U | (sub << 8)));
    for (unsigned sub=1; sub<=2; ++sub)
        CHECK(READ(0x1a00, sub, 4) == (0x60000010U | (sub << 8)));
    CHECK(DENY(0x1600, 1, 4, 0) == 0x06010002U);
    CHECK(DENY(0x1c13, 1, 2, 0) == 0x06010002U);
    CHECK(DENY(0x3999, 1, 0, 0) == 0x06020000U);
}

static void configure(unsigned mode)
{
    CHECK(READ(0x2005, 9, 1) == 0);
    (void)DENY(0x2001, 1, 2, 777);
    WRITE(0x2001, 1, 2, 37);
    CHECK(READ(0x2001, 1, 2) == 37);
    WRITE(0x2005, 1, 1, mode);
    for (unsigned i=0; i<6; ++i)
        WRITE(0x2005, 2+i, 2, mode || i<3 ? 300 + 10*i : 0);
    WRITE(0x2005, 8, 2, 1);
    CHECK(READ(0x2005, 9, 1) == 1);
    for (unsigned i=0; i<6; ++i)
        CHECK(READ(0x2003, 1+i, 2) == (mode || i<3 ? 300 + 10*i : 0));
    (void)DENY(0x2005, 9, 1, 0);
}

static void commissioning(void)
{
    CHECK(READ(0x2000, 1, 2) == LIGHT_PROTOCOL);
    CHECK(READ(0x2000, 3, 4) == LIGHT_CALIBRATION);
    CHECK(READ(0x2002, 1, 2) == 253 && READ(0x2002, 2, 1) == 1);
    for (unsigned i=0; i<3; ++i)
        CHECK(READ(0x2006, 1+i, 4) == 0x37a0b111U + i);
    CHECK(DENY(0x2006, 1, 4, 0) == 0x06010002U);
    CHECK(DENY(0x2005, 8, 2, 1) == 0x06090030U); /* no binding */
    (void)DENY(0x2005, 1, 1, 2);
    (void)DENY(0x2004, 2, 1, 3);
    (void)DENY(0x2004, 3, 2, 1);
    WRITE(0x2004, 1, 1, 0);
    WRITE(0x2004, 2, 1, 2);
    WRITE(0x2004, 3, 2, 300);
    WRITE(0x2004, 4, 1, 1);
    CHECK(READ(0x2004, 1, 1) == 0 && READ(0x2004, 2, 1) == 2);
    CHECK(READ(0x2004, 3, 2) == 300 && READ(0x2004, 4, 1) == 1);
    configure(0);
    WRITE(0x2005, 2, 2, 1500); /* staged only */
    CHECK(READ(0x2005, 9, 1) == 0);
    CHECK(DENY(0x2005, 8, 2, 1) == 0x06090030U);
    CHECK(READ(0x2002, 3, 2) == LIGHT_OK && READ(0x2007, 1, 4) == 0);
    CHECK(READ(0x2003, 1, 2) == 300);
    WRITE(0x2005, 2, 2, 500);
    WRITE(0x2005, 5, 2, 300);
    CHECK(DENY(0x2005, 8, 2, 1) == 0x06090030U); /* W forbidden in HDR */
    WRITE(0x2005, 5, 2, 0);
    WRITE(0x2005, 8, 2, 1);
    CHECK(READ(0x2003, 1, 2) == 500);
    WRITE(0x2001, 1, 2, 776);
    CHECK(READ(0x2001, 1, 2) == 776 && READ(0x2005, 9, 1) == 0);
    CHECK(!lit);
}

static void dac_retry(void)
{
    CHECK(READ(0x2002, 8, 2) == 1);
    CHECK(READ(0x2007, 0, 1) == 2);
    CHECK(READ(0x2007, 1, 4) == 0 && READ(0x2007, 2, 2) == 0);
    CHECK(DENY(0x2002, 8, 2, 0) == 0x06010002U);
    CHECK(DENY(0x2007, 1, 4, 1) == 0x06010002U);
    CHECK(DENY(0x2007, 2, 2, 1) == 0x06010002U);
    CHECK(DENY(0x2007, 3, 0, 0) == 0x06090011U);

    WRITE(0x2001, 1, 2, 37);
    WRITE(0x2005, 1, 1, 0);
    WRITE(0x2005, 2, 2, 100); /* R only, DAC 1 NACK at transmit */
    inject_dac_failure(0x01010004U, 0x0201U);
    CHECK(DENY(0x2005, 8, 2, 1) == 0x06060000U);
    CHECK(READ(0x2002, 3, 2) == LIGHT_DAC);
    CHECK(READ(0x2005, 9, 1) == 0 && READ(0x2003, 1, 2) == 0);
    CHECK(READ(0x2007, 1, 4) == 0x01010004U && READ(0x2007, 2, 2) == 0x0201U);
    CHECK(get16(AL_STATUS) == PREOP && !lit && !prepared);

    /* A new failure replaces the driver snapshot even if the fault is latched. */
    WRITE(0x2005, 1, 1, 1);
    WRITE(0x2005, 7, 2, 110);
    inject_dac_failure(0x02054746U, 0x0202U); /* DAC 2, channel 2, low byte */
    CHECK(DENY(0x2005, 8, 2, 1) == 0x06060000U);
    CHECK(READ(0x2007, 1, 4) == 0x02054746U && READ(0x2007, 2, 2) == 0x0202U);
    CHECK(READ(0x2005, 9, 1) == 0 && !lit && !prepared);

    WRITE(0x2005, 8, 2, 1); /* same mailbox session */
    CHECK(READ(0x2007, 1, 4) == 0 && READ(0x2007, 2, 2) == 0);
    CHECK(READ(0x2005, 9, 1) == 1 && READ(0x2003, 1, 2) == 100);
    CHECK(READ(0x2002, 3, 2) == LIGHT_DAC); /* separate 0-2-0 reset required */
    CHECK(get16(AL_STATUS) == PREOP && !lit && !prepared && !commits);
}

static void output(uint16_t control, uint16_t target, const uint16_t *values)
{
    put16(RX,control);
    put16(RX+2,target);
    for (unsigned i=0; i<6; ++i) put16(RX+4+2*i,values ? values[i] : 0);
    const unsigned before = irq_events;
    raise_event(0x400);
    for (unsigned i=0; i<3; ++i) poll();
    CHECK(!(get16(AL_EVENT) & 0x400) && irq_events > before);
}

static void advance_ms(bool sync)
{
    now_ns += 1000000U;
    if (sync && now_ns % LIGHT_CYCLE_NS == 0) {
        if (get16(0x0982) == 0) {
            CHECK(mem[0x098e] == 0);
            mem[0x098e] = 1;
        }
        Light_OnSync(Light_Ticks(), false);
    }
    Light_OnTick();
    poll();
    poll();
}

static void next_sync(void)
{
    do { advance_ms(true); } while (now_ns % LIGHT_CYCLE_NS);
}

static uint16_t target(void) { return (uint16_t)(now_ns / LIGHT_CYCLE_NS + 1U); }

static void enter_op(void)
{
    setup_pd();
    al_request(SAFEOP);
    CHECK(get16(AL_STATUS) == SAFEOP && get16(AL_CODE) == 0);
    CHECK((get16(AL_MASK) & 0x400) != 0);
    CHECK(!(mem[SM2+7] & 1) && !(mem[SM3+7] & 1));
    next_sync();
    advance_ms(true);
    output(0, target(), NULL);
    al_request(OP);
    for (unsigned i=0; i<100 && get16(AL_STATUS)!=OP; ++i) {
        next_sync();
        advance_ms(true);
        output(0, target(), NULL);
    }
    CHECK(get16(AL_STATUS) == OP && get16(AL_CODE) == 0);
    for (unsigned i=0; i<8; ++i) {
        next_sync();
        advance_ms(true);
        output(0, target(), NULL);
    }
    CHECK(received && published && dc_samples && protected_writes);
    if (get16(0x0982)) CHECK(!sync_acks);
    else CHECK(sync_acks >= dc_samples && mem[0x098e] == 0);
    const unsigned before = received, interrupts = irq_events;
    EscPort_IrqLatch();  /* a stale edge must not replay an old RxPDO */
    poll();
    CHECK(received == before && irq_events > interrupts);
    CHECK((get16(TX) & 3) == 3 && !(get16(TX) & 0x2c));
    CHECK(!lit && !commits);
}

static void run_once(unsigned mode)
{
    const uint16_t duty[6] = {65535, 0x33aa, 0x220e, mode?111:0, mode?222:0, mode?333:0};
    const uint16_t cycle = target();
    unsigned count = commits;
    output(1, cycle, duty);
    CHECK(prepared && !lit && commits == count);
    next_sync();
    CHECK(lit && commits == count+1);
    CHECK(!memcmp(duty, actual_duty, sizeof duty));
    CHECK((get16(TX) & 0x0f) == 0x0f && get16(TX+2) == cycle);
}

static void rejected_setup(const char *arg)
{
    setup_pd();
    if (!strcmp(arg, "bad-sm")) put16(SM2+2, 6);
    else if (!strcmp(arg, "bad-dc")) put32(DC_PERIOD, 1000000U);
    else if (!strcmp(arg, "bad-wd")) put16(0x420, 0);
    else if (!strcmp(arg, "bad-unclocked")) mem[DC_ACT] = 0;
    else CHECK(0);
    al_request(SAFEOP);
    CHECK(get16(AL_STATUS) == (PREOP | AL_ERROR));
    CHECK(!lit && !commits);
    if (!strcmp(arg, "bad-sm")) CHECK(get16(AL_CODE) == 0x1d);
    if (!strcmp(arg, "bad-dc")) CHECK(get16(AL_CODE) == 0x36);
    if (!strcmp(arg, "bad-wd")) CHECK(get16(AL_CODE) == 0x1f);
    if (!strcmp(arg, "bad-unclocked")) CHECK(get16(AL_CODE) == 0x30);
}

static void post_op(const char *arg, unsigned mode)
{
    (void)DENY(0x2001, 1, 2, 38);
    CHECK(READ(0x2001, 1, 2) == 37);
    run_once(mode);
    if (!strcmp(arg, "watchdog")) {
        put16(WD_STATE, 0);
        poll();
        CHECK(get16(AL_STATUS) == (SAFEOP | AL_ERROR));
        CHECK(get16(AL_CODE) == 0x1b && !lit && !prepared);
    } else if (!strcmp(arg, "sync-loss")) {
        for (unsigned i=0; i<12; ++i) advance_ms(false);
        CHECK(!lit && !prepared);
        CHECK(Light_Diagnostics().fault == LIGHT_SYNC);
        CHECK(get16(AL_STATUS) == (SAFEOP|AL_ERROR) && get16(AL_CODE) == 0x2c);
    } else if (!strcmp(arg, "miss")) {
        next_sync();
        CHECK(!lit && !prepared);
        CHECK(Light_Diagnostics().fault == LIGHT_LATE);
        CHECK((get16(TX) & 0x6cU) == 0x60U);
    } else if (!strcmp(arg, "late")) {
        advance_ms(true);
        output(1, (uint16_t)(target()-1), NULL);
        CHECK(!lit && !prepared && Light_Diagnostics().fault == LIGHT_LATE);
    } else if (!strcmp(arg, "forbidden")) {
        const uint16_t onlyWhite[6] = {0,0,0,100,0,0};
        advance_ms(true);
        output(1,target(),onlyWhite);
        CHECK(!lit && !prepared && Light_Diagnostics().fault == LIGHT_INVALID);
    } else if (!strcmp(arg, "exit")) {
        al_request(SAFEOP);
        CHECK(get16(AL_STATUS) == SAFEOP && !lit && !prepared);
    } else if (!strcmp(arg, "spi-loss")) {
        /* This covers a failed DC read inside LightSsc_Poll. A top-level
         * SPI failure is handled separately by the MCU runtime. */
        const uint16_t red[6] = {65535,0,0,0,0,0};
        advance_ms(true);
        output(1,target(),red);
        CHECK(lit && prepared);
        dc_read_error = true;
        next_sync();
        CHECK(!lit && !prepared && EscPort_Failed());
        CHECK(Light_Diagnostics().fault == LIGHT_COMMS);
    } else if (!strcmp(arg, "restore")) {
        advance_ms(true);
        output(3, 0, NULL);
        CHECK(Light_Diagnostics().fault == LIGHT_INVALID && !lit);
        next_sync();
        CHECK(READ(0x2002, 3, 2) == LIGHT_INVALID);
        CHECK(READ(0x2002, 6, 4) == 1);
        const unsigned controls[] = {0,2,0};
        for (unsigned i=0; i<3; ++i) {
            advance_ms(true);
            output((uint16_t)controls[i], target(), NULL);
            next_sync();
        }
        CHECK(READ(0x2002, 3, 2) == LIGHT_OK);
        CHECK((get16(TX) & 0x0f) == 3);
        advance_ms(true);
        run_once(mode);
    } else if (!strcmp(arg, "wrap")) {
        bool wrapped = false;
        const uint16_t red[6] = {65535,0,0,0,0,0};
        for (unsigned i=0; i<100; ++i) {
            advance_ms(true);
            uint16_t t = target();
            output(1, t, red);
            next_sync();
            CHECK(lit && get16(TX+2) == t && (get16(TX) & 0xf) == 0xf);
            if (t == 0) wrapped = true;
        }
        CHECK(wrapped);
        output(0,0,NULL);
        CHECK(!lit);
    } else {
        CHECK(!strcmp(arg, "rgb") || !strcmp(arg, "six") || !strcmp(arg, "pulse"));
        /* A scheduled zero recipe stays enabled and reports its cycle. */
        advance_ms(true);
        uint16_t black = target();
        output(1, black, NULL);
        CHECK(lit && prepared);
        next_sync();
        CHECK(!lit && commits == 2 && get16(TX+2) == black);
        CHECK((get16(TX) & 0x0f) == 0x0f);
        advance_ms(true);
        run_once(mode);
        output(0, 0, NULL);
        CHECK(!lit && !prepared);
        next_sync();
        CHECK((get16(TX) & 0x0c) == 0);
        al_request(SAFEOP);
        CHECK(get16(AL_STATUS) == SAFEOP);
        al_request(PREOP);
        CHECK(get16(AL_STATUS) == PREOP);
        al_request(INIT);
        CHECK(get16(AL_STATUS) == INIT);
    }
}

int main(int argc, char **argv)
{
    CHECK(argc == 2);
    const char *arg = argv[1];
    unsigned mode = !strcmp(arg, "six");
    if (!strcmp(arg, "wrap")) now_ns = 65440ULL * LIGHT_CYCLE_NS;
    origin_ms = (uint32_t)(now_ns/1000000U);
    preop();
    if (!strcmp(arg, "mapping")) {
        mapping();
    } else if (!strcmp(arg, "commission")) {
        commissioning();
    } else if (!strcmp(arg, "dac-retry")) {
        dac_retry();
    } else if (!strcmp(arg, "sm-stuck")) {
        /* SSC's enable loop must stop even if SM2 never accepts the write. */
        configure(0);
        setup_pd();
        sm_stuck = true;
        al_request(SAFEOP);
        CHECK(EscPort_Failed() && !lit);
    } else {
        configure(mode);
        if (!strncmp(arg, "bad-", 4)) {
            rejected_setup(arg);
        } else {
            if (!strcmp(arg, "pulse")) put16(0x0982, 10);
            enter_op();
            post_op(arg,mode);
        }
    }
    printf("PASS %-11s AL=%02x code=%04x rx=%u tx=%u commits=%u\n",
           arg,get16(AL_STATUS),get16(AL_CODE),received,published,commits);
    return 0;
}
