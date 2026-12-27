#ifndef CONNECTX4_DMA_ADDRESS_H
#define CONNECTX4_DMA_ADDRESS_H

#include <stddef.h>
#include <stdint.h>

/* The miniport requests 32-bit DMA mappings through NDIS. */
static inline int ConnectX4DmaRangeFits(uint64_t address, size_t length)
{
    return address != 0 && address <= UINT32_MAX && length != 0 &&
           length - 1 <= UINT32_MAX - address;
}

#endif
