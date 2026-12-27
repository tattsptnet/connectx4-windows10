#include "ndis_ethernet.h"

void ConnectX4NdisFreePackets(ConnectX4NdisEthernet *ethernet)
{
    if (ethernet->receive_list != NULL) {
        NdisFreeNetBufferList(ethernet->receive_list);
        ethernet->receive_list = NULL;
    }
    if (ethernet->receive_mdl != NULL) {
        IoFreeMdl(ethernet->receive_mdl);
        ethernet->receive_mdl = NULL;
    }
    if (ethernet->receive_pool != NULL) {
        NdisFreeNetBufferListPool(ethernet->receive_pool);
        ethernet->receive_pool = NULL;
    }
}

NDIS_STATUS ConnectX4NdisCreatePackets(ConnectX4NdisEthernet *ethernet,
    NDIS_HANDLE adapter, ConnectX4EthernetIo *io)
{
    NET_BUFFER_LIST_POOL_PARAMETERS parameters = {0};

    if (ethernet == NULL || io == NULL || adapter == NULL) {
        return NDIS_STATUS_INVALID_PARAMETER;
    }
    ethernet->io = io;
    ethernet->adapter = adapter;
    ethernet->lookahead = 1500;
    parameters.Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
    parameters.Header.Revision = NET_BUFFER_LIST_POOL_PARAMETERS_REVISION_1;
    parameters.Header.Size = NDIS_SIZEOF_NET_BUFFER_LIST_POOL_PARAMETERS_REVISION_1;
    parameters.ProtocolId = NDIS_PROTOCOL_ID_DEFAULT;
    parameters.fAllocateNetBuffer = TRUE;
    parameters.PoolTag = 'X4cM';
    ethernet->receive_pool = NdisAllocateNetBufferListPool(adapter, &parameters);
    if (ethernet->receive_pool == NULL) {
        return NDIS_STATUS_RESOURCES;
    }
    ethernet->receive_mdl = IoAllocateMdl(ethernet->receive_bytes,
        sizeof(ethernet->receive_bytes), FALSE, FALSE, NULL);
    if (ethernet->receive_mdl == NULL) {
        ConnectX4NdisFreePackets(ethernet);
        return NDIS_STATUS_RESOURCES;
    }
    MmBuildMdlForNonPagedPool(ethernet->receive_mdl);
    ethernet->receive_list = NdisAllocateNetBufferAndNetBufferList(
        ethernet->receive_pool, 0, 0, ethernet->receive_mdl, 0, 0);
    if (ethernet->receive_list == NULL) {
        ConnectX4NdisFreePackets(ethernet);
        return NDIS_STATUS_RESOURCES;
    }
    ethernet->receive_list->SourceHandle = adapter;
    return NDIS_STATUS_SUCCESS;
}

NDIS_STATUS ConnectX4NdisSendOneList(ConnectX4NdisEthernet *ethernet,
                                   PNET_BUFFER_LIST list)
{
    PNET_BUFFER buffer = NET_BUFFER_LIST_FIRST_NB(list);
    size_t lengths[ConnectX4EthernetSlots];
    size_t slots = 0;

    if (buffer == NULL) {
        return NDIS_STATUS_INVALID_DATA;
    }
    for (; buffer != NULL; buffer = NET_BUFFER_NEXT_NB(buffer)) {
        ULONG length = NET_BUFFER_DATA_LENGTH(buffer);
        uint8_t *staging;
        const uint8_t *frame;

        if (length < 14 || length > ConnectX4FrameCapacity) {
            return NDIS_STATUS_INVALID_LENGTH;
        }
        staging = ConnectX4PeekSendBuffer(ethernet->io, slots);
        if (staging == NULL) {
            return NDIS_STATUS_RESOURCES;
        }
        frame = NdisGetDataBuffer(buffer, length, staging, 1, 0);
        if (frame == NULL) {
            return NDIS_STATUS_RESOURCES;
        }
        if (frame != staging) {
            RtlCopyMemory(staging, frame, length);
        }
        lengths[slots++] = length;
    }
    for (size_t slot = 0; slot < slots; ++slot) {
        if (ConnectX4PostSend(ethernet->io, lengths[slot]) != ConnectX4IoDone) {
            return NDIS_STATUS_FAILURE;
        }
    }
    return NDIS_STATUS_SUCCESS;
}

static int SameMac(const uint8_t *left, const uint8_t *right)
{
    return RtlCompareMemory(left, right, ConnectX4MacBytes) == ConnectX4MacBytes;
}

static int FilterAccepts(const ConnectX4NdisEthernet *ethernet)
{
    static const uint8_t broadcast[ConnectX4MacBytes] = {
        0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF
    };
    ULONG filter = ethernet->packet_filter;
    const uint8_t *destination = ethernet->receive_bytes;

    if ((filter & NDIS_PACKET_TYPE_PROMISCUOUS) != 0) {
        return 1;
    }
    if ((destination[0] & 1) == 0) {
        return (filter & NDIS_PACKET_TYPE_DIRECTED) != 0 &&
               SameMac(destination, ethernet->mac);
    }
    if (SameMac(destination, broadcast)) {
        return (filter & NDIS_PACKET_TYPE_BROADCAST) != 0;
    }
    if ((filter & NDIS_PACKET_TYPE_ALL_MULTICAST) != 0) {
        return 1;
    }
    if ((filter & NDIS_PACKET_TYPE_MULTICAST) != 0) {
        for (ULONG index = 0; index < ethernet->multicast_count; ++index) {
            if (SameMac(destination, ethernet->multicast[index])) {
                return 1;
            }
        }
    }
    return 0;
}

ConnectX4IoResult ConnectX4NdisGetReceive(ConnectX4NdisEthernet *ethernet,
                                        size_t *packet_size)
{
    ConnectX4IoResult result = ConnectX4PollReceive(ethernet->io,
        ethernet->receive_bytes, sizeof(ethernet->receive_bytes), packet_size);

    if (result == ConnectX4IoDone && !FilterAccepts(ethernet)) {
        *packet_size = 0;
    }
    return result;
}

void ConnectX4NdisIndicateReceive(ConnectX4NdisEthernet *ethernet, size_t size)
{
    PNET_BUFFER_LIST list = ethernet->receive_list;
    PNET_BUFFER buffer = NET_BUFFER_LIST_FIRST_NB(list);
    ULONG flags = NDIS_RECEIVE_FLAGS_RESOURCES;

    if (size == 0 || size > sizeof(ethernet->receive_bytes)) {
        return;
    }
    NET_BUFFER_DATA_LENGTH(buffer) = (ULONG)size;
    NET_BUFFER_DATA_OFFSET(buffer) = 0;
    NET_BUFFER_CURRENT_MDL(buffer) = ethernet->receive_mdl;
    NET_BUFFER_CURRENT_MDL_OFFSET(buffer) = 0;
    NET_BUFFER_LIST_NEXT_NBL(list) = NULL;
    if (KeGetCurrentIrql() == DISPATCH_LEVEL) {
        flags |= NDIS_RECEIVE_FLAGS_DISPATCH_LEVEL;
    }
    NdisMIndicateReceiveNetBufferLists(ethernet->adapter, list, NDIS_DEFAULT_PORT_NUMBER,
                                      1, flags);
}
