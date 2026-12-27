#ifndef CONNECTX4_NDIS_HCA_H
#define CONNECTX4_NDIS_HCA_H

#include "ndis_resources.h"
#include "hca.h"

typedef struct ConnectX4FirmwarePage {
    LIST_ENTRY link;
    PVOID buffer;
    NDIS_PHYSICAL_ADDRESS address;
    uint16_t function;
} ConnectX4FirmwarePage;

typedef struct ConnectX4NdisHca {
    ConnectX4Hca firmware;
    ConnectX4IssiResult issi;
    NDIS_HANDLE adapter;
    LIST_ENTRY device_pages;
    LIST_ENTRY spare_pages;
    unsigned page_count;
    unsigned spare_count;
    size_t startup_pages_requested;
    size_t startup_pages_in_batch;
    int enabled;
    int initialized;
    int reset_required;
} ConnectX4NdisHca;

/* MiniportInitializeEx, PASSIVE_LEVEL. BAR0 and command DMA are already bound. */
ConnectX4HcaStatus ConnectX4BootNdisHca(ConnectX4NdisHca *hca,
    const ConnectX4NdisResources *resources, ConnectX4PcieTransport *transport);

/* PASSIVE_LEVEL. Stop all queue activity and destroy Ethernet objects first. */
ConnectX4HcaStatus ConnectX4StopNdisHca(ConnectX4NdisHca *hca);
ConnectX4HcaStatus ConnectX4NdisPageEvent(ConnectX4NdisHca *hca,
    uint16_t function, int32_t count);

/* Invoked only after PCI reset, or after the bus confirms removal and no DMA. */
void ConnectX4FreeNdisHcaAfterQuiesce(ConnectX4NdisHca *hca);

#endif
