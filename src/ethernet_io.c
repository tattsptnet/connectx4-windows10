#include <ntddk.h>

#include "ethernet_io.h"
#include "ethernet_objects.h"

enum {
    PacketBufferBytes = ConnectX4EthernetSlots * ConnectX4FrameCapacity,
    SendDoorbellWord = (ConnectX4WorkDoorbell + 4) / sizeof(uint32_t),
    ReceiveDoorbellWord = ConnectX4WorkDoorbell / sizeof(uint32_t),
    SendCqDoorbellWord = ConnectX4SendCqDoorbell / sizeof(uint32_t),
    ReceiveCqDoorbellWord = ConnectX4ReceiveCqDoorbell / sizeof(uint32_t),
    BlueFlameAlternateWords = 0x100 / sizeof(uint64_t)
};

static size_t Slot(uint32_t cursor)
{
    return cursor % ConnectX4EthernetSlots;
}

static void SetDoorbell(volatile uint32_t *doorbell, uint32_t value)
{
    KeMemoryBarrier();
    *doorbell = RtlUlongByteSwap(value);
}

static int PostRx(ConnectX4EthernetIo *io)
{
    size_t index = Slot(io->rx_producer);
    volatile uint8_t *entry = io->receive_ring + index * ConnectX4RxEntryBytes;
    uint64_t address = io->receive_buffers_dma + index * ConnectX4FrameCapacity;

    if (!ConnectX4BuildReceive(entry, io->local_key, address)) {
        io->fault = 1;
        return 0;
    }
    ++io->rx_producer;
    return 1;
}

int ConnectX4PostInitialReceives(ConnectX4EthernetIo *io)
{
    if (io == NULL || io->running || io->fault || io->send_ring == NULL ||
        io->receive_ring == NULL || io->doorbells == NULL || io->blue_flame == NULL ||
        io->send_cq == NULL || io->receive_cq == NULL || io->send_buffers == NULL ||
        io->receive_buffers == NULL || io->queue_id > 0xFFFFFFu ||
        io->send_buffers_dma == 0 || io->receive_buffers_dma == 0 ||
        io->send_buffers_dma > UINT64_MAX - (PacketBufferBytes - 1) ||
        io->receive_buffers_dma > UINT64_MAX - (PacketBufferBytes - 1)) {
        return 0;
    }
    io->tx_producer = 0;
    io->tx_consumer = 0;
    io->rx_producer = 0;
    io->rx_consumer = 0;
    io->send_cq_consumer = 0;
    io->receive_cq_consumer = 0;
    io->blue_flame_offset = 0;
    for (size_t index = 0; index < ConnectX4EthernetSlots; ++index) {
        if (!PostRx(io)) {
            return 0;
        }
    }
    SetDoorbell(io->doorbells + ReceiveDoorbellWord, io->rx_producer & 0xFFFF);
    io->running = 1;
    return 1;
}

uint8_t *ConnectX4PeekSendBuffer(ConnectX4EthernetIo *io, size_t offset)
{
    uint32_t used = io->tx_producer - io->tx_consumer;
    if (!io->running || io->fault || used >= ConnectX4EthernetSlots ||
        offset >= ConnectX4EthernetSlots - used) {
        return NULL;
    }
    return io->send_buffers + Slot(io->tx_producer + (uint32_t)offset) *
           ConnectX4FrameCapacity;
}

ConnectX4IoResult ConnectX4PostSend(ConnectX4EthernetIo *io, size_t length)
{
    volatile uint8_t *entry;
    uint8_t *buffer;
    size_t slot;
    size_t wire_length;
    ULONG64 doorbell_value = 0;

    if (!io->running || io->fault) {
        return ConnectX4IoFault;
    }
    if (length < 14 || length > ConnectX4FrameCapacity) {
        return ConnectX4IoBadFrame;
    }
    buffer = ConnectX4PeekSendBuffer(io, 0);
    if (buffer == NULL) {
        return ConnectX4IoIdle;
    }
    slot = Slot(io->tx_producer);
    entry = io->send_ring + slot * ConnectX4TxEntryBytes;
    wire_length = length < ConnectX4MinWireFrame ? ConnectX4MinWireFrame : length;
    RtlZeroMemory(buffer + length, wire_length - length);
    if (!ConnectX4BuildSend(entry, (uint16_t)io->tx_producer, io->queue_id, io->local_key,
                            io->send_buffers_dma + slot * ConnectX4FrameCapacity,
                            buffer, wire_length)) {
        io->fault = 1;
        return ConnectX4IoFault;
    }
    for (unsigned byte = 0; byte < sizeof(doorbell_value); ++byte) {
        doorbell_value |= (ULONG64)entry[byte] << (byte * 8);
    }
    ++io->tx_producer;
    SetDoorbell(io->doorbells + SendDoorbellWord, io->tx_producer & 0xFFFF);
    KeMemoryBarrier();
    WRITE_REGISTER_ULONG64(io->blue_flame + io->blue_flame_offset, doorbell_value);
    io->blue_flame_offset ^= BlueFlameAlternateWords;
    return ConnectX4IoDone;
}

static ConnectX4IoResult Poll(ConnectX4EthernetIo *io,
    volatile uint8_t *ring, uint32_t *consumer, uint32_t expected_wqe,
    int receive, ConnectX4Completion *completion)
{
    ConnectX4CompletionStatus status;

    if (!io->running || io->fault) {
        return ConnectX4IoFault;
    }
    if (!ConnectX4CompletionOwned(ring, *consumer)) {
        return ConnectX4IoIdle;
    }
    KeMemoryBarrier();
    status = ConnectX4ReadCompletion(ring, *consumer, receive, completion);
    if ((status != ConnectX4CompletionSuccess && status != ConnectX4CompletionError) ||
        completion->work_id != (uint16_t)expected_wqe) {
        io->fault = 1;
        return ConnectX4IoFault;
    }
    ++*consumer;
    SetDoorbell(io->doorbells + (receive ? ReceiveCqDoorbellWord : SendCqDoorbellWord),
                *consumer & 0xFFFFFF);
    return status == ConnectX4CompletionSuccess ? ConnectX4IoDone : ConnectX4IoPacketError;
}

ConnectX4IoResult ConnectX4PollSend(ConnectX4EthernetIo *io)
{
    ConnectX4Completion completion;
    ConnectX4IoResult status;

    if (io->tx_consumer == io->tx_producer) {
        return io->running && !io->fault ? ConnectX4IoIdle : ConnectX4IoFault;
    }
    status = Poll(io, io->send_cq, &io->send_cq_consumer, io->tx_consumer, 0, &completion);
    if (status == ConnectX4IoDone || status == ConnectX4IoPacketError) {
        ++io->tx_consumer;
        if (status == ConnectX4IoDone) {
            ++io->send_success;
        } else {
            ++io->send_errors;
        }
    }
    return status;
}

ConnectX4IoResult ConnectX4PollReceive(ConnectX4EthernetIo *io,
    uint8_t *frame, size_t capacity, size_t *length)
{
    ConnectX4Completion completion;
    ConnectX4IoResult status;

    if (length == NULL || frame == NULL) {
        return ConnectX4IoBadFrame;
    }
    *length = 0;
    status = Poll(io, io->receive_cq, &io->receive_cq_consumer,
                  io->rx_consumer, 1, &completion);
    if (status != ConnectX4IoDone && status != ConnectX4IoPacketError) {
        return status;
    }
    if (status == ConnectX4IoDone) {
        ++io->receive_success;
    } else {
        ++io->receive_errors;
    }
    if (status == ConnectX4IoDone) {
        if (capacity >= completion.length) {
            const uint8_t *buffer = io->receive_buffers +
                Slot(io->rx_consumer) * ConnectX4FrameCapacity;
            RtlCopyMemory(frame, buffer, completion.length);
            *length = completion.length;
        } else {
            status = ConnectX4IoBadFrame;
        }
    }
    ++io->rx_consumer;
    if (!PostRx(io)) {
        return ConnectX4IoFault;
    }
    SetDoorbell(io->doorbells + ReceiveDoorbellWord, io->rx_producer & 0xFFFF);
    return status;
}
