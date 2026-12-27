#ifndef CONNECTX4_NDIS_RESOURCES_H
#define CONNECTX4_NDIS_RESOURCES_H

#include <ndis.h>
#include "pcie_transport.h"

typedef struct ConnectX4NdisResources {
    NDIS_HANDLE adapter;
    PVOID bar0;
    ULONG bar0_length;
    PVOID command_buffer;
    NDIS_PHYSICAL_ADDRESS command_address;
    PVOID input_mailboxes;
    NDIS_PHYSICAL_ADDRESS input_mailbox_address;
    PVOID output_mailboxes;
    NDIS_PHYSICAL_ADDRESS output_mailbox_address;
    ConnectX4PcieTransport transport;
} ConnectX4NdisResources;

/*
 * PASSIVE_LEVEL. Call from MiniportInitializeEx after setting registration
 * attributes and registering scatter/gather DMA. Supply the translated
 * resource corresponding to BAR0. Use a fresh resource instance per PF.
 */
NDIS_STATUS ConnectX4AllocateNdisResources(
    ConnectX4NdisResources *resources, NDIS_HANDLE adapter,
    const CM_PARTIAL_RESOURCE_DESCRIPTOR *bar0, uint32_t timeout_ms,
    BOOLEAN require_quiescent_queue);

/*
 * PASSIVE_LEVEL. After successful allocation, the owner must stop command
 * submission and quiesce device DMA before releasing the mapping and memory.
 */
void ConnectX4ReleaseNdisResources(ConnectX4NdisResources *resources);

#endif
