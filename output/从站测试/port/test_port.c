/* Host-only test of the real HW_EscRead path, independent of the mock SSC bus. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "el9800hw.h"

/* Host memset tolerates misalignment, unlike the word helper emitted by ARMCC
 * for the SSC MEM_ADDR pointer. Reject a regression even on x86 hosts. */
#define memset(...) forbidden_bulk_clear_in_esc_port()
#include "../../../code/EtherCAT/Port/et1100.c"
#undef memset

static void check_failed_read(unsigned offset, UINT16 length, int isr)
{
    uint32_t storage[36];
    uint8_t *raw = (uint8_t *)storage;
    const unsigned first = 4U + offset;
    assert(first + length < sizeof storage);
    assert(((uintptr_t)(raw + first) & 3U) == offset);
    memset(storage, 0xa5, sizeof storage);

    /* RX echoes TX, including the final 0xff byte. MISO low during the status
     * probe forces rejection after writing the full simulated response. */
    gpio.IDR = ECAT_EEPROM_LOADED_Pin;
    spi.SR = SPI_SR_TXE | SPI_SR_RXNE;
    state = PORT_RUNNING;
    fault = ESC_PORT_OK;
    if (isr)
        HW_EscReadIsr((MEM_ADDR *)(raw + first), ESC_SYNCMAN_REG_OFFSET, length);
    else
        HW_EscRead((MEM_ADDR *)(raw + first), ESC_SYNCMAN_REG_OFFSET, length);
    assert(EscPort_LastError() == (length ? ESC_PORT_SPI_STATUS : ESC_PORT_OK));
    assert(!inTransfer);
    for (unsigned i = 0; i < sizeof storage; ++i)
        assert(raw[i] == ((first <= i && i < first + length) ? 0U : 0xa5U));

    /* A subsequent call with the first error already latched must discard
     * stale bytes too, even though no SPI exchange starts. */
    if (length) {
        memset(raw + first, 0x5a, length);
        HW_EscRead((MEM_ADDR *)(raw + first), ESC_SYNCMAN_REG_OFFSET, length);
        assert(EscPort_LastError() == ESC_PORT_SPI_STATUS && EscPort_Failed());
        assert(raw[first-1] == 0xa5 && raw[first+length] == 0xa5);
        for (unsigned i = 0; i < length; ++i) assert(raw[first+i] == 0);
    }
}

int main(void)
{
    const UINT16 lengths[] = {0, 1, 2, 3, 4, 7, SIZEOF_SM_REGISTER, 9, 16, 128, 129};
    assert(sizeof(MEM_ADDR) == 4 && SIZEOF_SM_REGISTER == 8);
    for (unsigned i = 0; i < sizeof lengths / sizeof lengths[0]; ++i)
        for (unsigned offset = 0; offset < 4; ++offset)
            for (int isr = 0; isr < 2; ++isr)
                check_failed_read(offset, lengths[i], isr);
    puts("PASS ET1100 read failure: 4 alignments, 11 lengths, 2 entry points, guards and fault latch");
    return 0;
}
