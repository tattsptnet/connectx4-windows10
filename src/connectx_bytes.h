#ifndef CONNECTX4_BYTES_H
#define CONNECTX4_BYTES_H

#include <stddef.h>
#include <stdint.h>

static inline void ConnectX4WriteBe(volatile uint8_t *bytes, size_t count,
                                    uint64_t value)
{
    while (count != 0) {
        bytes[--count] = (uint8_t)value;
        value >>= 8;
    }
}

static inline uint64_t ConnectX4ReadBe(const volatile uint8_t *bytes, size_t count)
{
    uint64_t value = 0;
    for (size_t byte = 0; byte < count; ++byte) {
        value = (value << 8) | bytes[byte];
    }
    return value;
}

#endif
