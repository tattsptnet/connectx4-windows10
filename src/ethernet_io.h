#ifndef CONNECTX4_ETHERNET_IO_H
#define CONNECTX4_ETHERNET_IO_H

#include "ethernet_ring.h"

typedef struct ConnectX4EthernetIo {
    volatile uint8_t *send_ring;
    volatile uint8_t *receive_ring;
    volatile uint8_t *send_cq;
    volatile uint8_t *receive_cq;
    volatile uint32_t *doorbells;
    volatile uint64_t *blue_flame;
    uint8_t *send_buffers;
    uint8_t *receive_buffers;
    uint64_t send_buffers_dma;
    uint64_t receive_buffers_dma;
    uint32_t queue_id;
    uint32_t local_key;
    uint32_t tx_producer;
    uint32_t tx_consumer;
    uint32_t rx_producer;
    uint32_t rx_consumer;
    uint32_t send_cq_consumer;
    uint32_t receive_cq_consumer;
    uint64_t send_success;
    uint64_t send_errors;
    uint64_t receive_success;
    uint64_t receive_errors;
    unsigned blue_flame_offset;
    int running;
    int fault;
} ConnectX4EthernetIo;

typedef enum ConnectX4IoResult {
    ConnectX4IoDone,
    ConnectX4IoIdle,
    ConnectX4IoBadFrame,
    ConnectX4IoPacketError,
    ConnectX4IoFault
} ConnectX4IoResult;

/*
 * Fill all pointers and DMA addresses first. Buffers are contiguous coherent
 * DMA regions of ConnectX4EthernetSlots * ConnectX4FrameCapacity bytes.
 * Bind blue_flame to the allocated UAR at offset 0x800. Bind doorbells to
 * the base of their page. Call serialized, with the firmware queues ready.
 */
int ConnectX4PostInitialReceives(ConnectX4EthernetIo *io);

/*
 * Call all I/O helpers under the same queue serialization. A send buffer
 * remains reserved until polled completion. Receiving copies before repost.
 */
uint8_t *ConnectX4PeekSendBuffer(ConnectX4EthernetIo *io, size_t offset);
ConnectX4IoResult ConnectX4PostSend(ConnectX4EthernetIo *io, size_t length);
ConnectX4IoResult ConnectX4PollSend(ConnectX4EthernetIo *io);
ConnectX4IoResult ConnectX4PollReceive(ConnectX4EthernetIo *io,
    uint8_t *frame, size_t capacity, size_t *length);

#endif
