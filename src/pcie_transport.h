#ifndef CONNECTX4_PCIE_TRANSPORT_H
#define CONNECTX4_PCIE_TRANSPORT_H

#include "command_queue.h"
#include "issi.h"

typedef struct ConnectX4PcieTransport {
    ConnectX4CommandMemory memory;
    volatile uint8_t *bar0;
    uint32_t previous_queue_high;
    uint32_t previous_queue_low;
    ConnectX4QueueStatus last_status;
    uint8_t last_delivery_status;
    uint8_t token;
    uint32_t timeout_ms;
    int unusable;
} ConnectX4PcieTransport;

/*
 * Windows kernel, PASSIVE_LEVEL. Call once per PCI function, with a mapped
 * BAR0 and three disjoint, zero-initialized, coherent DMA allocations.
 * The descriptor points to a full 4 KiB command page at command_page_dma.
 * Keep the allocations and mapping until the PCI function is quiesced,
 * including after a timeout. Serialize calls and surprise-removal handling.
 */
ConnectX4QueueStatus ConnectX4StartPcieTransport(
    ConnectX4PcieTransport *transport, volatile uint8_t *bar0, size_t bar_size,
    const ConnectX4CommandMemory *memory, uint64_t command_page_dma,
    uint32_t timeout_ms, int require_quiescent);

/* Call after the firmware has acknowledged shutdown and DMA is quiescent. */
void ConnectX4DetachPcieTransport(ConnectX4PcieTransport *transport);

/* Signature compatible with ConnectX4Command. */
int ConnectX4SendPcieCommand(
    void *context, const uint8_t *input, size_t input_size,
    uint8_t *output, size_t output_capacity, size_t *output_size);

#endif
