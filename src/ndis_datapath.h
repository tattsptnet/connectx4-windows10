#ifndef CONNECTX4_NDIS_DATAPATH_H
#define CONNECTX4_NDIS_DATAPATH_H

#include "ethernet_objects.h"
#include "ndis_ethernet.h"
#include "ndis_hca.h"

typedef struct ConnectX4NdisDataPath {
    NDIS_HANDLE adapter;
    PVOID dma_buffer;
    NDIS_PHYSICAL_ADDRESS dma_address;
    ConnectX4EthernetObjects objects;
    ConnectX4EthernetIo io;
    ConnectX4NdisEthernet packets;
    volatile ULONG *eq_doorbell;
    uint32_t eq_consumer;
} ConnectX4NdisDataPath;

/* MiniportInitializeEx after HCA bring-up. Store data_path in nonpaged memory. */
NDIS_STATUS ConnectX4StartNdisDataPath(ConnectX4NdisDataPath *data_path,
    const ConnectX4NdisResources *resources, ConnectX4NdisHca *hca);

/*
 * Stop packet submissions and synchronously drain timer/DPC executions first.
 * If this fails, retain DMA buffers until a confirmed PCI reset or removal.
 */
ConnectX4HcaStatus ConnectX4StopNdisDataPath(ConnectX4NdisDataPath *data_path,
                                          ConnectX4NdisHca *hca);
void ConnectX4FreeNdisDataPathAfterQuiesce(ConnectX4NdisDataPath *data_path);
ConnectX4HcaStatus ConnectX4PollNdisEvents(ConnectX4NdisDataPath *data_path,
    ConnectX4NdisHca *hca, BOOLEAN *link_changed);

#endif
