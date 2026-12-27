#include "ndis_oid.h"

const NDIS_OID ConnectX4Oids[] = {
    OID_GEN_SUPPORTED_LIST,
    OID_GEN_CURRENT_LOOKAHEAD,
    OID_GEN_CURRENT_PACKET_FILTER,
    OID_GEN_INTERRUPT_MODERATION,
    OID_GEN_MAXIMUM_TOTAL_SIZE,
    OID_GEN_RCV_OK,
    OID_GEN_XMIT_OK,
    OID_GEN_RCV_ERROR,
    OID_GEN_XMIT_ERROR,
    OID_GEN_RECEIVE_BLOCK_SIZE,
    OID_GEN_RECEIVE_BUFFER_SPACE,
    OID_GEN_TRANSMIT_BLOCK_SIZE,
    OID_GEN_TRANSMIT_BUFFER_SPACE,
    OID_GEN_VENDOR_DESCRIPTION,
    OID_GEN_VENDOR_DRIVER_VERSION,
    OID_GEN_VENDOR_ID,
    OID_GEN_STATISTICS,
    OID_802_3_PERMANENT_ADDRESS,
    OID_802_3_CURRENT_ADDRESS,
    OID_802_3_MULTICAST_LIST,
    OID_802_3_MAXIMUM_LIST_SIZE
};

const ULONG ConnectX4OidsBytes = sizeof(ConnectX4Oids);

static NDIS_STATUS QueryResult(PNDIS_OID_REQUEST request,
                               const void *value, ULONG size)
{
    if (size > request->DATA.QUERY_INFORMATION.InformationBufferLength) {
        request->DATA.QUERY_INFORMATION.BytesNeeded = size;
        return NDIS_STATUS_BUFFER_TOO_SHORT;
    }
    if (size != 0) {
        NdisMoveMemory(request->DATA.QUERY_INFORMATION.InformationBuffer, value, size);
    }
    request->DATA.QUERY_INFORMATION.BytesWritten = size;
    return NDIS_STATUS_SUCCESS;
}

static NDIS_STATUS QueryCounter(PNDIS_OID_REQUEST request, ULONG64 counter)
{
    ULONG size = request->DATA.QUERY_INFORMATION.InformationBufferLength;
    if (size >= sizeof(counter)) {
        return QueryResult(request, &counter, sizeof(counter));
    }
    if (size >= sizeof(ULONG)) {
        ULONG low = (ULONG)counter;
        return QueryResult(request, &low, sizeof(low));
    }
    request->DATA.QUERY_INFORMATION.BytesNeeded = sizeof(counter);
    return NDIS_STATUS_BUFFER_TOO_SHORT;
}

static NDIS_STATUS Query(ConnectX4NdisEthernet *ethernet, PNDIS_OID_REQUEST request)
{
    const ConnectX4EthernetIo *io = ethernet->io;
    static const char description[] = "ConnectX-4 Ethernet";
    NDIS_STATISTICS_INFO statistics = {0};
    NDIS_INTERRUPT_MODERATION_PARAMETERS moderation = {0};
    ULONG value;

    switch (request->DATA.QUERY_INFORMATION.Oid) {
    case OID_GEN_SUPPORTED_LIST:
        return QueryResult(request, ConnectX4Oids, ConnectX4OidsBytes);
    case OID_GEN_VENDOR_DESCRIPTION:
        return QueryResult(request, description, sizeof(description));
    case OID_802_3_CURRENT_ADDRESS:
    case OID_802_3_PERMANENT_ADDRESS:
        return QueryResult(request, ethernet->mac, sizeof(ethernet->mac));
    case OID_802_3_MULTICAST_LIST:
        return QueryResult(request, ethernet->multicast,
                           ethernet->multicast_count * ConnectX4MacBytes);
    case OID_802_3_MAXIMUM_LIST_SIZE:
        value = ConnectX4MulticastCapacity;
        break;
    case OID_GEN_CURRENT_PACKET_FILTER:
        value = ethernet->packet_filter;
        break;
    case OID_GEN_XMIT_OK:
        return QueryCounter(request, io->send_success);
    case OID_GEN_RCV_OK:
        return QueryCounter(request, io->receive_success);
    case OID_GEN_XMIT_ERROR:
        return QueryCounter(request, io->send_errors);
    case OID_GEN_RCV_ERROR:
        return QueryCounter(request, io->receive_errors);
    case OID_GEN_STATISTICS:
        statistics.Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
        statistics.Header.Revision = NDIS_STATISTICS_INFO_REVISION_1;
        statistics.Header.Size = NDIS_SIZEOF_STATISTICS_INFO_REVISION_1;
        statistics.SupportedStatistics = NDIS_STATISTICS_FLAGS_VALID_XMIT_ERROR |
                                         NDIS_STATISTICS_FLAGS_VALID_RCV_ERROR;
        statistics.ifInErrors = io->receive_errors;
        statistics.ifOutErrors = io->send_errors;
        return QueryResult(request, &statistics, statistics.Header.Size);
    case OID_GEN_INTERRUPT_MODERATION:
        moderation.Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
        moderation.Header.Revision = NDIS_INTERRUPT_MODERATION_PARAMETERS_REVISION_1;
        moderation.Header.Size = NDIS_SIZEOF_INTERRUPT_MODERATION_PARAMETERS_REVISION_1;
        moderation.InterruptModeration = NdisInterruptModerationNotSupported;
        return QueryResult(request, &moderation, moderation.Header.Size);
    case OID_GEN_CURRENT_LOOKAHEAD:
        value = ethernet->lookahead;
        break;
    case OID_GEN_MAXIMUM_TOTAL_SIZE:
    case OID_GEN_TRANSMIT_BLOCK_SIZE:
    case OID_GEN_RECEIVE_BLOCK_SIZE:
        value = ConnectX4EthernetMtu + ConnectX4EthernetHeaderBytes;
        break;
    case OID_GEN_TRANSMIT_BUFFER_SPACE:
    case OID_GEN_RECEIVE_BUFFER_SPACE:
        value = ConnectX4EthernetSlots * ConnectX4FrameCapacity;
        break;
    case OID_GEN_VENDOR_DRIVER_VERSION:
        value = 0x00010000;
        break;
    case OID_GEN_VENDOR_ID:
        value = ((ULONG)ethernet->mac[0] << 16) | ((ULONG)ethernet->mac[1] << 8) |
                 ethernet->mac[2];
        break;
    default:
        return NDIS_STATUS_NOT_SUPPORTED;
    }
    return QueryResult(request, &value, sizeof(value));
}

static NDIS_STATUS Set(ConnectX4NdisEthernet *ethernet, PNDIS_OID_REQUEST request)
{
    const void *buffer = request->DATA.SET_INFORMATION.InformationBuffer;
    ULONG bytes = request->DATA.SET_INFORMATION.InformationBufferLength;
    ULONG value;

    switch (request->DATA.SET_INFORMATION.Oid) {
    case OID_GEN_CURRENT_LOOKAHEAD:
    case OID_GEN_CURRENT_PACKET_FILTER:
        if (bytes != sizeof(value)) {
            request->DATA.SET_INFORMATION.BytesNeeded = sizeof(value);
            return NDIS_STATUS_INVALID_LENGTH;
        }
        NdisMoveMemory(&value, buffer, sizeof(value));
        if (request->DATA.SET_INFORMATION.Oid == OID_GEN_CURRENT_PACKET_FILTER) {
            if ((value & ~ConnectX4SupportedFilters) != 0) {
                return NDIS_STATUS_NOT_SUPPORTED;
            }
            ethernet->packet_filter = value;
        } else if (value > ConnectX4EthernetMtu) {
            return NDIS_STATUS_INVALID_DATA;
        } else {
            ethernet->lookahead = value;
        }
        break;
    case OID_802_3_MULTICAST_LIST:
        if (bytes % ConnectX4MacBytes != 0) {
            return NDIS_STATUS_INVALID_LENGTH;
        }
        if (bytes > sizeof(ethernet->multicast)) {
            return NDIS_STATUS_MULTICAST_FULL;
        }
        if (bytes != 0) {
            NdisMoveMemory(ethernet->multicast, buffer, bytes);
        }
        ethernet->multicast_count = bytes / ConnectX4MacBytes;
        break;
    default:
        return NDIS_STATUS_NOT_SUPPORTED;
    }
    request->DATA.SET_INFORMATION.BytesRead = bytes;
    return NDIS_STATUS_SUCCESS;
}

NDIS_STATUS ConnectX4NdisEthernetOid(ConnectX4NdisEthernet *ethernet,
                                   PNDIS_OID_REQUEST request)
{
    switch (request->RequestType) {
    case NdisRequestQueryInformation:
    case NdisRequestQueryStatistics:
        request->DATA.QUERY_INFORMATION.BytesWritten = 0;
        request->DATA.QUERY_INFORMATION.BytesNeeded = 0;
        return Query(ethernet, request);
    case NdisRequestSetInformation:
        request->DATA.SET_INFORMATION.BytesRead = 0;
        request->DATA.SET_INFORMATION.BytesNeeded = 0;
        return Set(ethernet, request);
    default:
        return NDIS_STATUS_NOT_SUPPORTED;
    }
}
