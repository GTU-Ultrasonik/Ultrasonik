/* The header also compiles as plain C99 (for C firmware such as M3's core). */
#include "ultrasonik_contract.h"

#include <stdio.h>

int main(void)
{
    const char *chk = "123456789";
    uc_fan_cmd_t c = {3150, 2, UC_FCMD_ENABLE};
    uint8_t p[UC_MAX_PAYLOAD], f[UC_MAX_FRAME];
    uint8_t len = uc_pack_fan_cmd(p, &c);
    size_t n = uc_encode_frame(f, UC_FAN_CMD, 0xDEADBEEFu, 42u, p, len);
    /* M3's fan_cmd vector */
    static const uint8_t want[] = {0xa5, 0x5a, 0x10, 0x04, 0xef, 0xbe, 0xad, 0xde, 0x2a, 0x00, 0x00, 0x00,
                                   0x4e, 0x0c, 0x02, 0x01, 0x15, 0xf5};
    int ok = uc_crc16((const uint8_t *)chk, 9) == 0x29B1u && n == sizeof want && memcmp(f, want, n) == 0;
    printf("contract C99: %s\n", ok ? "ok" : "FAIL");
    return ok ? 0 : 1;
}
