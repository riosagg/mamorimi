#pragma once
#include <stddef.h>
static inline void mbedtls_platform_zeroize(void *value,size_t size)
{
    volatile unsigned char *bytes=value;
    while(size--)*bytes++=0;
}
