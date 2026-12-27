#include "ndis_resources.h"
#include "dma_address.h"

static BOOLEAN AllocateCommandMemory(NDIS_HANDLE adapter, ULONG length,
                                     PVOID *buffer, NDIS_PHYSICAL_ADDRESS *address)
{
    uint64_t dma;

    NdisMAllocateSharedMemory(adapter, length, FALSE, buffer, address);
    dma = (uint64_t)address->QuadPart;
    if (*buffer == NULL || !ConnectX4DmaRangeFits(dma, length) ||
        (dma & (ConnectX4CommandPageSize - 1)) != 0) {
        return FALSE;
    }
    NdisZeroMemory(*buffer, length);
    return TRUE;
}

void ConnectX4ReleaseNdisResources(ConnectX4NdisResources *resources)
{
    if (resources->command_buffer != NULL) {
        NdisMFreeSharedMemory(resources->adapter, ConnectX4CommandPageSize, FALSE,
                             resources->command_buffer, resources->command_address);
    }
    if (resources->input_mailboxes != NULL) {
        NdisMFreeSharedMemory(resources->adapter, ConnectX4MailboxBytes, FALSE,
            resources->input_mailboxes, resources->input_mailbox_address);
    }
    if (resources->output_mailboxes != NULL) {
        NdisMFreeSharedMemory(resources->adapter, ConnectX4MailboxBytes, FALSE,
            resources->output_mailboxes, resources->output_mailbox_address);
    }
    if (resources->bar0 != NULL) {
        NdisMUnmapIoSpace(resources->adapter, resources->bar0,
                         resources->bar0_length);
    }
    NdisZeroMemory(resources, sizeof(*resources));
}

NDIS_STATUS ConnectX4AllocateNdisResources(
    ConnectX4NdisResources *resources, NDIS_HANDLE adapter,
    const CM_PARTIAL_RESOURCE_DESCRIPTOR *bar0, uint32_t timeout_ms,
    BOOLEAN require_quiescent_queue)
{
    NDIS_STATUS status;
    ConnectX4QueueStatus queue_status;
    ConnectX4CommandMemory memory;

    if (resources == NULL || adapter == NULL || bar0 == NULL ||
        bar0->Type != CmResourceTypeMemory || bar0->u.Memory.Length < 4096 ||
        timeout_ms == 0 || KeGetCurrentIrql() != PASSIVE_LEVEL) {
        return NDIS_STATUS_INVALID_PARAMETER;
    }
    NdisZeroMemory(resources, sizeof(*resources));
    resources->adapter = adapter;
    resources->bar0_length = bar0->u.Memory.Length;
    status = NdisMMapIoSpace(&resources->bar0, adapter, bar0->u.Memory.Start,
                            resources->bar0_length);
    if (status != NDIS_STATUS_SUCCESS) {
        resources->bar0 = NULL;
        ConnectX4ReleaseNdisResources(resources);
        return status;
    }

    if (!AllocateCommandMemory(adapter, ConnectX4CommandPageSize,
            &resources->command_buffer, &resources->command_address) ||
        !AllocateCommandMemory(adapter, ConnectX4MailboxBytes,
            &resources->input_mailboxes, &resources->input_mailbox_address) ||
        !AllocateCommandMemory(adapter, ConnectX4MailboxBytes,
            &resources->output_mailboxes, &resources->output_mailbox_address)) {
        ConnectX4ReleaseNdisResources(resources);
        return NDIS_STATUS_RESOURCES;
    }

    memory.descriptor = resources->command_buffer;
    memory.input_mailboxes = resources->input_mailboxes;
    memory.output_mailboxes = resources->output_mailboxes;
    memory.input_dma = (uint64_t)resources->input_mailbox_address.QuadPart;
    memory.output_dma = (uint64_t)resources->output_mailbox_address.QuadPart;
    memory.mailbox_checksums = 0;
    queue_status = ConnectX4StartPcieTransport(
        &resources->transport, resources->bar0, resources->bar0_length,
        &memory, (uint64_t)resources->command_address.QuadPart,
        timeout_ms, require_quiescent_queue);
    if (queue_status != ConnectX4QueueOk) {
        uint32_t previous_high = resources->transport.previous_queue_high;
        uint32_t previous_low = resources->transport.previous_queue_low;
        ConnectX4ReleaseNdisResources(resources);
        resources->transport.last_status = queue_status;
        resources->transport.previous_queue_high = previous_high;
        resources->transport.previous_queue_low = previous_low;
        return queue_status == ConnectX4QueueTimedOut || queue_status == ConnectX4QueueExistingAddress
             ? NDIS_STATUS_ADAPTER_NOT_READY : NDIS_STATUS_ADAPTER_NOT_FOUND;
    }
    return NDIS_STATUS_SUCCESS;
}
