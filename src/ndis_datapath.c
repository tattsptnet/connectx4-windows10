#include "ndis_datapath.h"
#include "dma_address.h"
#include "ethernet_port.h"
#include "connectx_bytes.h"

enum {
    PageBytes = 4096,
    EventRingOffset = 0,
    SendCqOffset = PageBytes,
    ReceiveCqOffset = 2 * PageBytes,
    SendRingOffset = 3 * PageBytes,
    ReceiveRingOffset = 4 * PageBytes,
    DoorbellsOffset = 5 * PageBytes,
    SendBufferOffset = 6 * PageBytes,
    PacketBufferBytes = ConnectX4EthernetSlots * ConnectX4FrameCapacity,
    ReceiveBufferOffset = SendBufferOffset + PacketBufferBytes,
    AllocationBytes = ReceiveBufferOffset + PacketBufferBytes,
    BlueFlameOffset = 0x800,
    BlueFlameRegisterEnd = 0x908,
    EqPollDoorbellOffset = 0x48,
    EqEntryBytes = 64,
    EqEntries = PageBytes / EqEntryBytes,
    EqEventType = 1,
    EqOwner = 63,
    EqCqError = 4,
    EqPortChange = 9,
    EqPageRequest = 11
};

static int PhysicalAddresses(ConnectX4NdisDataPath *data_path, ConnectX4EthernetDma *dma)
{
    uint64_t address = (uint64_t)data_path->dma_address.QuadPart;

    if (!ConnectX4DmaRangeFits(address, AllocationBytes) ||
        (address & (PageBytes - 1)) != 0) {
        return 0;
    }
    dma->event_ring = address + EventRingOffset;
    dma->send_completion = address + SendCqOffset;
    dma->receive_completion = address + ReceiveCqOffset;
    dma->send_ring = address + SendRingOffset;
    dma->receive_ring = address + ReceiveRingOffset;
    dma->doorbells = address + DoorbellsOffset;
    return 1;
}

void ConnectX4FreeNdisDataPathAfterQuiesce(ConnectX4NdisDataPath *data_path)
{
    ConnectX4NdisFreePackets(&data_path->packets);
    if (data_path->dma_buffer != NULL) {
        NdisMFreeSharedMemory(data_path->adapter, AllocationBytes, FALSE,
                             data_path->dma_buffer, data_path->dma_address);
    }
    NdisZeroMemory(data_path, sizeof(*data_path));
}

NDIS_STATUS ConnectX4StartNdisDataPath(ConnectX4NdisDataPath *data_path,
    const ConnectX4NdisResources *resources, ConnectX4NdisHca *hca)
{
    ConnectX4EthernetDma dma;
    ConnectX4EthernetPort port;
    ConnectX4EthernetIo *io;
    uint8_t *base;
    uint64_t address;
    uint64_t uar_offset;
    NDIS_STATUS ndis_status;
    ConnectX4HcaStatus status;

    if (data_path == NULL || resources == NULL || hca == NULL ||
        resources->adapter == NULL || resources->bar0 == NULL || !hca->initialized) {
        return NDIS_STATUS_INVALID_PARAMETER;
    }
    NdisZeroMemory(data_path, sizeof(*data_path));
    data_path->adapter = resources->adapter;
    status = ConnectX4ReadEthernetPort(&hca->firmware, &port);
    if (status != ConnectX4HcaOk || port.min_inline_mode > 1) {
        return NDIS_STATUS_ADAPTER_NOT_READY;
    }
    NdisMAllocateSharedMemory(data_path->adapter, AllocationBytes, FALSE,
                             &data_path->dma_buffer, &data_path->dma_address);
    if (data_path->dma_buffer == NULL || !PhysicalAddresses(data_path, &dma)) {
        ConnectX4FreeNdisDataPathAfterQuiesce(data_path);
        return NDIS_STATUS_RESOURCES;
    }

    base = data_path->dma_buffer;
    address = (uint64_t)data_path->dma_address.QuadPart;
    NdisZeroMemory(base, AllocationBytes);
    NdisFillMemory(base + EventRingOffset, PageBytes, 0xFF);
    io = &data_path->io;
    io->send_ring = base + SendRingOffset;
    io->receive_ring = base + ReceiveRingOffset;
    io->send_cq = base + SendCqOffset;
    io->receive_cq = base + ReceiveCqOffset;
    io->doorbells = (volatile uint32_t *)(base + DoorbellsOffset);
    io->send_buffers = base + SendBufferOffset;
    io->receive_buffers = base + ReceiveBufferOffset;
    io->send_buffers_dma = address + SendBufferOffset;
    io->receive_buffers_dma = address + ReceiveBufferOffset;
    ConnectX4ResetCompletions(io->send_cq);
    ConnectX4ResetCompletions(io->receive_cq);
    ndis_status = ConnectX4NdisCreatePackets(&data_path->packets, data_path->adapter, io);
    if (ndis_status != NDIS_STATUS_SUCCESS) {
        ConnectX4FreeNdisDataPathAfterQuiesce(data_path);
        return ndis_status;
    }
    NdisMoveMemory(data_path->packets.mac, port.mac, sizeof(port.mac));

    KeMemoryBarrier();
    status = ConnectX4CreateEthernetObjects(&hca->firmware, &dma, &data_path->objects);
    if (status != ConnectX4HcaOk) {
        return NDIS_STATUS_FAILURE;
    }
    uar_offset = (uint64_t)data_path->objects.ids[ConnectX4Uar] * PageBytes;
    if (uar_offset + BlueFlameRegisterEnd > resources->bar0_length) {
        return NDIS_STATUS_DEVICE_FAILED;
    }
    io->blue_flame = (volatile uint64_t *)((uint8_t *)resources->bar0 +
                                           (size_t)uar_offset + BlueFlameOffset);
    data_path->eq_doorbell = (volatile ULONG *)((uint8_t *)resources->bar0 +
                                         (size_t)uar_offset + EqPollDoorbellOffset);
    io->queue_id = data_path->objects.ids[ConnectX4SendQueue];
    io->local_key = data_path->objects.reserved_lkey;
    return ConnectX4PostInitialReceives(io) ? NDIS_STATUS_SUCCESS : NDIS_STATUS_FAILURE;
}

ConnectX4HcaStatus ConnectX4PollNdisEvents(ConnectX4NdisDataPath *data_path,
    ConnectX4NdisHca *hca, BOOLEAN *link_changed)
{
    const volatile uint8_t *base = data_path->dma_buffer;
    uint32_t consumer = data_path->eq_consumer;
    ConnectX4HcaStatus status = ConnectX4HcaOk;

    *link_changed = FALSE;
    if (base == NULL || data_path->eq_doorbell == NULL) {
        return ConnectX4HcaInvalidArgument;
    }
    for (unsigned index = 0; index < EqEntries; ++index) {
        const volatile uint8_t *entry = base + (consumer % EqEntries) * EqEntryBytes;
        if ((entry[EqOwner] & 1u) != ((consumer / EqEntries) & 1u)) {
            break;
        }
        KeMemoryBarrier();
        ++consumer;
        switch (entry[EqEventType]) {
        case EqPortChange:
            *link_changed = TRUE;
            break;
        case EqPageRequest: {
            uint16_t function = (uint16_t)ConnectX4ReadBe(entry + 34, 2);
            uint32_t raw_count = (uint32_t)ConnectX4ReadBe(entry + 36, 4);
            int32_t count = raw_count <= INT32_MAX ? (int32_t)raw_count :
                            -1 - (int32_t)(UINT32_MAX - raw_count);
            if ((entry[33] & 1) != 0) {
                status = ConnectX4HcaInvalidReply;
            } else {
                status = ConnectX4NdisPageEvent(hca, function, count);
            }
            break;
        }
        case EqCqError:
        default:
            status = ConnectX4HcaInvalidReply;
            break;
        }
        if (status != ConnectX4HcaOk) {
            break;
        }
    }
    if (consumer != data_path->eq_consumer) {
        uint32_t doorbell = (consumer & 0xFFFFFF) |
            (data_path->objects.ids[ConnectX4EventQueue] << 24);
        KeMemoryBarrier();
        WRITE_REGISTER_ULONG(data_path->eq_doorbell, RtlUlongByteSwap(doorbell));
        data_path->eq_consumer = consumer;
    }
    return status;
}

ConnectX4HcaStatus ConnectX4StopNdisDataPath(ConnectX4NdisDataPath *data_path,
                                          ConnectX4NdisHca *hca)
{
    ConnectX4HcaStatus status;

    data_path->io.running = 0;
    status = ConnectX4DestroyEthernetObjects(&hca->firmware, &data_path->objects);
    if (status != ConnectX4HcaOk) {
        return status;
    }
    ConnectX4FreeNdisDataPathAfterQuiesce(data_path);
    return ConnectX4HcaOk;
}
