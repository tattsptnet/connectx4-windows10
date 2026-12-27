#ifndef CONNECTX4_NDIS_OID_H
#define CONNECTX4_NDIS_OID_H

#include "ndis_ethernet.h"

enum {
    ConnectX4SupportedFilters =
        NDIS_PACKET_TYPE_DIRECTED | NDIS_PACKET_TYPE_MULTICAST |
        NDIS_PACKET_TYPE_ALL_MULTICAST | NDIS_PACKET_TYPE_BROADCAST |
        NDIS_PACKET_TYPE_PROMISCUOUS,
    ConnectX4EthernetMtu = 1500,
    ConnectX4EthernetHeaderBytes = 14
};

extern const NDIS_OID ConnectX4Oids[];
extern const ULONG ConnectX4OidsBytes;

/* Call serialized with packet processing. This routine does not pend requests. */
NDIS_STATUS ConnectX4NdisEthernetOid(ConnectX4NdisEthernet *ethernet,
                                   PNDIS_OID_REQUEST request);

#endif
