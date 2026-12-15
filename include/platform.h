#ifndef MUSE_PLATFORM_H
#define MUSE_PLATFORM_H

#include <time.h>
#include "mbedtls/platform_time.h"

void platform_init(void);
int mbedtls_hardware_poll(void *data, unsigned char *output, size_t len, size_t *olen);
mbedtls_time_t platform_time(mbedtls_time_t *t);

#endif
