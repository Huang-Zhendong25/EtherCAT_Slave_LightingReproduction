#pragma once
// Offline-only adapter. Include with -Itest_code/mock_sii, never in production.
#include <cstdint>
struct ecx_portt {};
struct ecx_contextt { ecx_portt port; };
enum {
    EC_TIMEOUTRET=2000, EC_TIMEOUTSAFE=20000, EC_MAXSLAVE=800,
    EC_STATE_INIT=1, EC_STATE_PRE_OP=2, EC_STATE_SAFE_OP=4, EC_STATE_OPERATIONAL=8,
    EC_STATE_ERROR=0x10, ECT_SII_SM=41,
    ECT_REG_TYPE=0, ECT_REG_STADR=0x10, ECT_REG_DLSTAT=0x110,
    ECT_REG_ALSTAT=0x130, ECT_REG_ALSTATCODE=0x134, ECT_REG_PDICTL=0x140,
    ECT_REG_LLCNT=0x310, ECT_REG_EEPCFG=0x500, ECT_REG_EEPCTL=0x502,
    ECT_REG_EEPSTAT=0x502, ECT_REG_EEPDAT=0x508, EC_ECMD_READ=0x100,
    EC_ECMD_WRITE=0x201, EC_ESTAT_R64=0x40, EC_ESTAT_BUSY=0x8000, EC_ESTAT_EMASK=0x7800
};
int ecx_BRD(ecx_portt*, uint16_t, uint16_t, uint16_t, void*, int);
int ecx_APRD(ecx_portt*, uint16_t, uint16_t, uint16_t, void*, int);
int ecx_APWR(ecx_portt*, uint16_t, uint16_t, uint16_t, void*, int);
