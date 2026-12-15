// platform.c - 3DS platform glue for mbedTLS (entropy + wall clock).
//
// Entropy comes from the console's ps:ps RNG through the ssl:C service
// (sslcGenerateRandomData), which is the same source libctru's own TLS uses.
// Wall-clock time comes from the RTC via osGetTime() (milliseconds since
// 1900-01-01, so subtract the Unix epoch offset).

#include <stddef.h>
#include <stdint.h>
#include <time.h>

#include <3ds.h>

#include "mbedtls/platform_time.h"
#include "mbedtls/entropy.h"

#include "platform.h"

#define UNIX_EPOCH_OFFSET_S 2208988800ULL

static int g_rng_ready = 0;

void platform_init(void)
{
    if (!g_rng_ready) {
        if (R_SUCCEEDED(sslcInit(0))) {
            sslcSeedRNG();
            g_rng_ready = 1;
        }
    }
    mbedtls_platform_set_time(platform_time);
}

mbedtls_time_t platform_time(mbedtls_time_t *t)
{
    u64 ms = osGetTime();
    time_t unix_s = (time_t)(ms / 1000ULL) - (time_t)UNIX_EPOCH_OFFSET_S;
    if (t)
        *t = unix_s;
    return unix_s;
}

mbedtls_ms_time_t mbedtls_ms_time(void)
{
    u64 ms = osGetTime();
    u64 epoch_ms = (u64)UNIX_EPOCH_OFFSET_S * 1000ULL;
    return (mbedtls_ms_time_t)(ms > epoch_ms ? ms - epoch_ms : 0);
}

int mbedtls_hardware_poll(void *data, unsigned char *output, size_t len, size_t *olen)
{
    (void)data;
    *olen = 0;
    if (!g_rng_ready) {
        if (R_FAILED(sslcInit(0)))
            return -1;
        sslcSeedRNG();
        g_rng_ready = 1;
    }
    size_t off = 0;
    while (off < len) {
        u32 chunk = (len - off) > 0x1000 ? 0x1000 : (u32)(len - off);
        if (R_FAILED(sslcGenerateRandomData(output + off, chunk)))
            return -1;
        off += chunk;
    }
    *olen = len;
    return 0;
}
