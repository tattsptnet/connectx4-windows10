#include <ntddk.h>

#include "pcie_transport.h"

enum {
    FirmwareRevisionOffset = 0x00,
    CommandRevisionOffset = 0x04,
    CommandAddressHighOffset = 0x10,
    CommandAddressLowOffset = 0x14,
    DoorbellOffset = 0x18,
    InitializingOffset = 0x1FC,
    CommandRevision = 5,
    SlotZero = 1,
    HundredNsPerMs = 10000
};

static uint32_t ReadBar(volatile uint8_t *bar0, size_t offset)
{
    return RtlUlongByteSwap(
        READ_REGISTER_ULONG((volatile ULONG *)(bar0 + offset)));
}

static void WriteBar(volatile uint8_t *bar0, size_t offset, uint32_t value)
{
    WRITE_REGISTER_ULONG((volatile ULONG *)(bar0 + offset),
                         RtlUlongByteSwap(value));
}

static void WaitOneMillisecond(void)
{
    LARGE_INTEGER delay;

    delay.QuadPart = -HundredNsPerMs;
    KeDelayExecutionThread(KernelMode, FALSE, &delay);
}

static int Expired(uint64_t started, uint32_t timeout_ms)
{
    return KeQueryInterruptTime() - started >=
           (uint64_t)timeout_ms * HundredNsPerMs;
}

ConnectX4QueueStatus ConnectX4StartPcieTransport(
    ConnectX4PcieTransport *transport, volatile uint8_t *bar0, size_t bar_size,
    const ConnectX4CommandMemory *memory, uint64_t command_page_dma,
    uint32_t timeout_ms, int require_quiescent)
{
    uint32_t revision;
    uint32_t high;
    uint32_t low;
    uint64_t started;
    ConnectX4QueueStatus status;

    if (transport == NULL || bar0 == NULL || memory == NULL ||
        memory->descriptor == NULL || bar_size < InitializingOffset + 4 ||
        ((ULONG_PTR)bar0 & 3) != 0 ||
        command_page_dma == 0 ||
        (command_page_dma & (ConnectX4CommandPageSize - 1)) != 0 ||
        timeout_ms == 0 || KeGetCurrentIrql() != PASSIVE_LEVEL) {
        return ConnectX4QueueBadArgument;
    }

    *transport = (ConnectX4PcieTransport){0};
    revision = ReadBar(bar0, CommandRevisionOffset) >> 16;
    if (revision != CommandRevision) {
        transport->last_status = ConnectX4QueueUnsupportedGeometry;
        return transport->last_status;
    }
    transport->previous_queue_high = ReadBar(bar0, CommandAddressHighOffset);
    transport->previous_queue_low = ReadBar(bar0, CommandAddressLowOffset);
    status = ConnectX4ValidateCommandWindow(
        transport->previous_queue_high, transport->previous_queue_low, require_quiescent);
    if (status == ConnectX4QueueOk && require_quiescent &&
        ConnectX4CommandWindowHasAddress(transport->previous_queue_high,
                                         transport->previous_queue_low)) {
        /* Verify that the disabled function is stable before changing its queue. */
        uint32_t initializing = ReadBar(bar0, InitializingOffset);
        WaitOneMillisecond();
        if ((initializing & 0x80000000u) != 0 ||
            ReadBar(bar0, InitializingOffset) != initializing ||
            ReadBar(bar0, CommandAddressHighOffset) != transport->previous_queue_high ||
            ReadBar(bar0, CommandAddressLowOffset) != transport->previous_queue_low) {
            status = ConnectX4QueueExistingAddress;
        }
    }
    transport->last_status = status;
    if (status != ConnectX4QueueOk) {
        return status;
    }

    transport->memory = *memory;
    transport->bar0 = bar0;
    transport->timeout_ms = timeout_ms;
    KeMemoryBarrier();
    WriteBar(bar0, CommandAddressHighOffset, (uint32_t)(command_page_dma >> 32));
    WriteBar(bar0, CommandAddressLowOffset, (uint32_t)command_page_dma);
    high = ReadBar(bar0, CommandAddressHighOffset);
    low = ReadBar(bar0, CommandAddressLowOffset);
    status = ConnectX4VerifyCommandAddress(high, low, command_page_dma);
    if (status == ConnectX4QueueOk) {
        started = KeQueryInterruptTime();
        for (;;) {
            uint32_t initializing = ReadBar(bar0, InitializingOffset);
            if (initializing == UINT32_MAX) {
                status = ConnectX4QueueDeliveryError;
                break;
            }
            if ((initializing & 0x80000000u) == 0) {
                break;
            }
            if (Expired(started, timeout_ms)) {
                status = ConnectX4QueueTimedOut;
                break;
            }
            WaitOneMillisecond();
        }
    }
    if (status != ConnectX4QueueOk) {
        /* No command doorbell has been rung for this queue. */
        ConnectX4DetachPcieTransport(transport);
    }
    transport->last_status = status;
    return status;
}

void ConnectX4DetachPcieTransport(ConnectX4PcieTransport *transport)
{
    volatile uint8_t *bar0 = transport->bar0;

    if (bar0 != NULL) {
        WriteBar(bar0, CommandAddressHighOffset, 0);
        WriteBar(bar0, CommandAddressLowOffset, 0);
        (void)ReadBar(bar0, FirmwareRevisionOffset);
        transport->bar0 = NULL;
    }
}

int ConnectX4SendPcieCommand(
    void *context, const uint8_t *input, size_t input_size,
    uint8_t *output, size_t output_capacity, size_t *output_size)
{
    ConnectX4PcieTransport *transport = context;
    uint64_t started;
    ConnectX4QueueStatus status;

    if (output_size == NULL) {
        return ConnectX4QueueBadArgument;
    }
    *output_size = 0;
    if (transport == NULL || transport->bar0 == NULL || output == NULL ||
        KeGetCurrentIrql() != PASSIVE_LEVEL) {
        return ConnectX4QueueBadArgument;
    }
    if (transport->unusable) {
        return transport->last_status;
    }

    transport->last_delivery_status = 0;
    if (++transport->token == 0) {
        transport->token = 1;
    }
    status = ConnectX4PrepareCommand(&transport->memory, transport->token,
                                    input, input_size, output_capacity);
    if (status != ConnectX4QueueOk) {
        transport->last_status = status;
        return status;
    }

    KeMemoryBarrier();
    WriteBar(transport->bar0, DoorbellOffset, SlotZero);
    started = KeQueryInterruptTime();
    while (ConnectX4CommandOwnedByDevice(&transport->memory)) {
        if (Expired(started, transport->timeout_ms)) {
            transport->unusable = 1;
            transport->last_status = ConnectX4QueueTimedOut;
            return ConnectX4QueueTimedOut;
        }
        WaitOneMillisecond();
    }
    KeMemoryBarrier();
    status = ConnectX4ReadCommand(&transport->memory, transport->token,
                                 output, output_capacity,
                                 &transport->last_delivery_status);
    transport->last_status = status;
    if (status == ConnectX4QueueTokenMismatch) {
        transport->unusable = 1;
    }
    if (status == ConnectX4QueueOk) {
        *output_size = output_capacity;
    }
    return status;
}
