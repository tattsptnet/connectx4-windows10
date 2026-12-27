#ifndef CONNECTX4_NDIS_ETHERNET_H
#define CONNECTX4_NDIS_ETHERNET_H

#include <ndis.h>
#include "ethernet_io.h"

enum {
    ConnectX4MacBytes = 6,
    ConnectX4MulticastCapacity = 32
};

typedef struct ConnectX4NdisEthernet {
    ConnectX4EthernetIo *io;
    NDIS_HANDLE adapter;
    NDIS_HANDLE receive_pool;
    PNET_BUFFER_LIST receive_list;
    PMDL receive_mdl;
    ULONG packet_filter;
    ULONG lookahead;
    uint8_t mac[ConnectX4MacBytes];
    uint8_t multicast[ConnectX4MulticastCapacity][ConnectX4MacBytes];
    ULONG multicast_count;
    uint8_t receive_bytes[ConnectX4FrameCapacity];
} ConnectX4NdisEthernet;

/* State is zero-initialized, nonpaged, and private to a PCI function. */
NDIS_STATUS ConnectX4NdisCreatePackets(ConnectX4NdisEthernet *ethernet,
    NDIS_HANDLE adapter, ConnectX4EthernetIo *io);
void ConnectX4NdisFreePackets(ConnectX4NdisEthernet *ethernet);

/* Caller serializes access to the transmit queue and completes the NBL. */
NDIS_STATUS ConnectX4NdisSendOneList(ConnectX4NdisEthernet *ethernet,
                                   PNET_BUFFER_LIST list);

/*
 * Only one receive poller may call these. Protect the poll and filter state
 * with queue serialization. Release the queue lock before indication.
 * The backing buffer is reused only after indication has returned.
 */
ConnectX4IoResult ConnectX4NdisGetReceive(ConnectX4NdisEthernet *ethernet,
                                        size_t *packet_size);
void ConnectX4NdisIndicateReceive(ConnectX4NdisEthernet *ethernet, size_t size);

#endif
