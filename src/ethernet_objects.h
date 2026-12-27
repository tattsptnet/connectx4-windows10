#ifndef CONNECTX4_ETHERNET_OBJECTS_H
#define CONNECTX4_ETHERNET_OBJECTS_H

#include "hca.h"

typedef struct ConnectX4EthernetDma {
    uint64_t event_ring;
    uint64_t send_completion;
    uint64_t receive_completion;
    uint64_t send_ring;
    uint64_t receive_ring;
    uint64_t doorbells;
} ConnectX4EthernetDma;

typedef enum ConnectX4EthernetObject {
    ConnectX4Uar,
    ConnectX4EventQueue,
    ConnectX4ProtectionDomain,
    ConnectX4TransportDomain,
    ConnectX4SendCompletion,
    ConnectX4ReceiveCompletion,
    ConnectX4SendInterface,
    ConnectX4SendQueue,
    ConnectX4ReceiveQueue,
    ConnectX4ReceiveInterface,
    ConnectX4IngressTable,
    ConnectX4IngressGroup,
    ConnectX4IngressEntry,
    ConnectX4EthernetObjectCount
} ConnectX4EthernetObject;

typedef struct ConnectX4EthernetObjects {
    uint32_t ids[ConnectX4EthernetObjectCount];
    size_t created;
    uint32_t reserved_lkey;
    int requires_reset;
} ConnectX4EthernetObjects;

/*
 * Use only after HCA initialization. Queue pages are 4 KiB aligned and
 * disjoint. The caller initializes all owner bits before creating objects.
 * The doorbell page contains separate cache lines for each CQ and the WQs.
 */
enum {
    ConnectX4SendCqDoorbell = 0,
    ConnectX4ReceiveCqDoorbell = 64,
    ConnectX4WorkDoorbell = 128
};
ConnectX4HcaStatus ConnectX4CreateEthernetObjects(ConnectX4Hca *hca,
    const ConnectX4EthernetDma *dma, ConnectX4EthernetObjects *objects);

/*
 * Stop packet submissions before teardown. Following an ambiguous failure,
 * keep all DMA mapped until the PCI function is confirmed quiescent.
 */
ConnectX4HcaStatus ConnectX4DestroyEthernetObjects(ConnectX4Hca *hca,
    ConnectX4EthernetObjects *objects);

#endif
