#include "ndis_hca.h"
#include "dma_address.h"

enum {
    FirmwarePageSize = 4096,
    FirmwarePageLimit = 8192,
    RuntimePageReserve = 64,
    StartupPageBatch = 1,
    QueryIssiOpcode = 0x10A,
    CommandDeliveryInternalError = 6
};

static void ReleaseFirmwarePage(ConnectX4NdisHca *hca, ConnectX4FirmwarePage *page)
{
    NdisMFreeSharedMemory(hca->adapter, FirmwarePageSize, FALSE,
                         page->buffer, page->address);
    NdisFreeMemory(page, 0, 0);
}

static ConnectX4FirmwarePage *AllocatePage(ConnectX4NdisHca *hca, uint16_t function)
{
    ConnectX4FirmwarePage *page = NdisAllocateMemoryWithTagPriority(
        hca->adapter, sizeof(*page), 'p4cM', NormalPoolPriority);

    if (page == NULL) {
        return NULL;
    }
    NdisZeroMemory(page, sizeof(*page));
    NdisMAllocateSharedMemory(hca->adapter, FirmwarePageSize, FALSE,
                             &page->buffer, &page->address);
    if (page->buffer == NULL) {
        NdisFreeMemory(page, 0, 0);
        return NULL;
    }
    if (!ConnectX4DmaRangeFits((uint64_t)page->address.QuadPart, FirmwarePageSize) ||
        (page->address.QuadPart & (FirmwarePageSize - 1))) {
        ReleaseFirmwarePage(hca, page);
        return NULL;
    }
    page->function = function;
    NdisZeroMemory(page->buffer, FirmwarePageSize);
    return page;
}

static ConnectX4HcaStatus GiveBatch(ConnectX4NdisHca *hca, uint16_t function,
                                   size_t count)
{
    ConnectX4FirmwarePage *pages[ConnectX4PageBatch];
    uint64_t addresses[ConnectX4PageBatch];
    size_t allocated = 0;
    ConnectX4HcaStatus status = ConnectX4HcaInvalidArgument;

    while (allocated < count) {
        ConnectX4FirmwarePage *page = AllocatePage(hca, function);
        if (page == NULL) {
            break;
        }
        pages[allocated] = page;
        addresses[allocated++] = (uint64_t)page->address.QuadPart;
    }
    if (allocated == count) {
        KeMemoryBarrier();
        status = ConnectX4GivePages(&hca->firmware, function, addresses, count);
        if (status == ConnectX4HcaOk || status == ConnectX4HcaTransportError ||
            status == ConnectX4HcaInvalidReply) {
            for (size_t index = 0; index < count; ++index) {
                InsertTailList(&hca->device_pages, &pages[index]->link);
            }
            hca->page_count += (unsigned)count;
            hca->reset_required = status != ConnectX4HcaOk;
            return status;
        }
    }
    while (allocated != 0) {
        ReleaseFirmwarePage(hca, pages[--allocated]);
    }
    return status;
}

static ConnectX4HcaStatus SupplyPages(ConnectX4NdisHca *hca, ConnectX4PagePhase phase)
{
    ConnectX4PageRequest request = {0};
    ConnectX4HcaStatus status = ConnectX4QueryPages(&hca->firmware, phase, &request);
    size_t remaining;

    if (status != ConnectX4HcaOk) {
        return status;
    }
    if (request.count < 0 || (unsigned)request.count > FirmwarePageLimit - hca->page_count) {
        return ConnectX4HcaInvalidReply;
    }
    remaining = (size_t)request.count;
    hca->startup_pages_requested = remaining;
    while (remaining != 0) {
        hca->startup_pages_in_batch = StartupPageBatch;
        status = GiveBatch(hca, request.function, StartupPageBatch);
        if (status != ConnectX4HcaOk) {
            return status;
        }
        remaining -= StartupPageBatch;
    }
    return ConnectX4HcaOk;
}

static ConnectX4HcaStatus FirmwareAction(ConnectX4NdisHca *hca, ConnectX4HcaAction action)
{
    ConnectX4HcaStatus status = ConnectX4RunHcaAction(&hca->firmware, action);
    if (status == ConnectX4HcaTransportError || status == ConnectX4HcaInvalidReply) {
        hca->reset_required = 1;
    }
    return status;
}

ConnectX4HcaStatus ConnectX4BootNdisHca(ConnectX4NdisHca *hca,
    const ConnectX4NdisResources *resources, ConnectX4PcieTransport *transport)
{
    ConnectX4HcaStatus status;
    ConnectX4IssiStatus issi_status;

    if (hca == NULL || resources == NULL || transport == NULL ||
        resources->adapter == NULL || transport->bar0 == NULL) {
        return ConnectX4HcaInvalidArgument;
    }
    NdisZeroMemory(hca, sizeof(*hca));
    InitializeListHead(&hca->device_pages);
    InitializeListHead(&hca->spare_pages);
    hca->adapter = resources->adapter;
    hca->firmware.command = ConnectX4SendPcieCommand;
    hca->firmware.context = transport;

    status = FirmwareAction(hca, ConnectX4EnableHca);
    if (status != ConnectX4HcaOk) {
        return status;
    }
    hca->enabled = 1;
    issi_status = ConnectX4NegotiateIssi(hca->firmware.command, transport, &hca->issi);
    /*
     * A returned QUERY_ISSI with delivery error 6 leaves the queue available.
     * The ConnectX-4 also supports selecting ISSI 1 directly. Require the
     * firmware's successful SET_ISSI completion before using that interface.
     */
    if (issi_status == ConnectX4IssiTransportFailure &&
        hca->issi.opcode == QueryIssiOpcode &&
        transport->last_status == ConnectX4QueueDeliveryError &&
        transport->last_delivery_status == CommandDeliveryInternalError) {
        issi_status = ConnectX4SelectIssiOne(hca->firmware.command, transport, &hca->issi);
    }
    if (issi_status != ConnectX4IssiReady) {
        BOOLEAN transport_failed = issi_status == ConnectX4IssiTransportFailure;
        BOOLEAN rejected_delivery = transport->last_status == ConnectX4QueueDeliveryError &&
                                    transport->last_delivery_status != 0;
        /* A returned descriptor with a delivery error did not execute ISSI. */
        hca->reset_required = (transport_failed && !rejected_delivery) ||
                              issi_status == ConnectX4IssiInvalidReply;
        return transport_failed ? ConnectX4HcaTransportError :
               (issi_status == ConnectX4IssiInvalidReply ? ConnectX4HcaInvalidReply :
                                                         ConnectX4HcaFirmwareError);
    }
    status = SupplyPages(hca, ConnectX4BootPages);
    if (status == ConnectX4HcaOk) {
        status = SupplyPages(hca, ConnectX4InitPages);
    }
    if (status != ConnectX4HcaOk) {
        return status;
    }
    status = FirmwareAction(hca, ConnectX4InitializeHca);
    if (status != ConnectX4HcaOk) {
        return status;
    }
    hca->initialized = 1;
    status = SupplyPages(hca, ConnectX4RegularPages);
    if (status != ConnectX4HcaOk) {
        return status;
    }
    for (unsigned index = 0; index < RuntimePageReserve; ++index) {
        ConnectX4FirmwarePage *page = AllocatePage(hca, 0);
        if (page == NULL) {
            break;
        }
        InsertTailList(&hca->spare_pages, &page->link);
        ++hca->spare_count;
    }
    return ConnectX4HcaOk;
}

static ConnectX4FirmwarePage *FindPage(ConnectX4NdisHca *hca,
                                       uint16_t function, uint64_t address)
{
    for (LIST_ENTRY *link = hca->device_pages.Flink; link != &hca->device_pages;
         link = link->Flink) {
        ConnectX4FirmwarePage *page = CONTAINING_RECORD(link, ConnectX4FirmwarePage, link);
        if (page->function == function && (uint64_t)page->address.QuadPart == address) {
            return page;
        }
    }
    return NULL;
}

ConnectX4HcaStatus ConnectX4StopNdisHca(ConnectX4NdisHca *hca)
{
    ConnectX4HcaStatus status;

    if (hca == NULL || hca->reset_required) {
        return ConnectX4HcaInvalidArgument;
    }
    if (hca->initialized) {
        status = FirmwareAction(hca, ConnectX4TeardownHca);
        if (status != ConnectX4HcaOk) {
            hca->reset_required = 1;
            return status;
        }
        hca->initialized = 0;
    }
    while (!IsListEmpty(&hca->device_pages)) {
        uint64_t addresses[ConnectX4PageBatch];
        size_t returned = 0;
        ConnectX4FirmwarePage *first = CONTAINING_RECORD(
            hca->device_pages.Flink, ConnectX4FirmwarePage, link);
        uint16_t function = first->function;
        size_t capacity = hca->page_count < ConnectX4PageBatch
                        ? hca->page_count : ConnectX4PageBatch;

        status = ConnectX4ReclaimPages(&hca->firmware, function, addresses,
                                       capacity, &returned);
        if (status != ConnectX4HcaOk || returned == 0) {
            hca->reset_required = 1;
            return status != ConnectX4HcaOk ? status : ConnectX4HcaInvalidReply;
        }
        for (size_t index = 0; index < returned; ++index) {
            ConnectX4FirmwarePage *page = FindPage(hca, function, addresses[index]);
            if (page == NULL) {
                hca->reset_required = 1;
                return ConnectX4HcaInvalidReply;
            }
            RemoveEntryList(&page->link);
            --hca->page_count;
            ReleaseFirmwarePage(hca, page);
        }
    }
    if (!hca->enabled) {
        return ConnectX4HcaOk;
    }
    status = FirmwareAction(hca, ConnectX4DisableHca);
    if (status != ConnectX4HcaOk) {
        hca->reset_required = 1;
        return status;
    }
    hca->enabled = 0;
    ConnectX4FreeNdisHcaAfterQuiesce(hca);
    return ConnectX4HcaOk;
}

ConnectX4HcaStatus ConnectX4NdisPageEvent(ConnectX4NdisHca *hca,
    uint16_t function, int32_t count)
{
    uint64_t addresses[ConnectX4PageBatch];
    ConnectX4FirmwarePage *pages[ConnectX4PageBatch];
    ConnectX4HcaStatus status;
    size_t requested;

    if (hca->reset_required || !hca->initialized) {
        return ConnectX4HcaInvalidArgument;
    }
    if (count == 0) {
        return ConnectX4HcaOk;
    }
    if (count > 0) {
        requested = (size_t)count;
        if (requested > hca->spare_count ||
            requested > FirmwarePageLimit - hca->page_count ||
            requested > ConnectX4PageBatch) {
            return ConnectX4RejectPageRequest(&hca->firmware, function);
        }
        for (size_t index = 0; index < requested; ++index) {
            LIST_ENTRY *link = RemoveHeadList(&hca->spare_pages);
            pages[index] = CONTAINING_RECORD(link, ConnectX4FirmwarePage, link);
            pages[index]->function = function;
            NdisZeroMemory(pages[index]->buffer, FirmwarePageSize);
            addresses[index] = (uint64_t)pages[index]->address.QuadPart;
        }
        KeMemoryBarrier();
        status = ConnectX4GivePages(&hca->firmware, function, addresses, requested);
        if (status == ConnectX4HcaFirmwareError) {
            for (size_t index = 0; index < requested; ++index) {
                InsertTailList(&hca->spare_pages, &pages[index]->link);
            }
        } else {
            for (size_t index = 0; index < requested; ++index) {
                InsertTailList(&hca->device_pages, &pages[index]->link);
            }
            hca->spare_count -= (unsigned)requested;
            hca->page_count += (unsigned)requested;
            hca->reset_required = status != ConnectX4HcaOk;
        }
        return status;
    }

    requested = (size_t)(-(int64_t)count);
    while (requested != 0) {
        size_t capacity = requested < ConnectX4PageBatch ? requested : ConnectX4PageBatch;
        size_t returned = 0;
        status = ConnectX4ReclaimPages(&hca->firmware, function, addresses,
                                       capacity, &returned);
        if (status != ConnectX4HcaOk || returned == 0) {
            hca->reset_required = 1;
            return status != ConnectX4HcaOk ? status : ConnectX4HcaInvalidReply;
        }
        for (size_t index = 0; index < returned; ++index) {
            ConnectX4FirmwarePage *page = FindPage(hca, function, addresses[index]);
            if (page == NULL) {
                hca->reset_required = 1;
                return ConnectX4HcaInvalidReply;
            }
            RemoveEntryList(&page->link);
            InsertTailList(&hca->spare_pages, &page->link);
            ++hca->spare_count;
            --hca->page_count;
        }
        requested -= returned;
    }
    return ConnectX4HcaOk;
}

void ConnectX4FreeNdisHcaAfterQuiesce(ConnectX4NdisHca *hca)
{
    while (!IsListEmpty(&hca->device_pages)) {
        LIST_ENTRY *link = RemoveHeadList(&hca->device_pages);
        ReleaseFirmwarePage(hca, CONTAINING_RECORD(link, ConnectX4FirmwarePage, link));
    }
    while (!IsListEmpty(&hca->spare_pages)) {
        LIST_ENTRY *link = RemoveHeadList(&hca->spare_pages);
        ReleaseFirmwarePage(hca, CONTAINING_RECORD(link, ConnectX4FirmwarePage, link));
    }
    hca->page_count = 0;
    hca->spare_count = 0;
    hca->enabled = 0;
    hca->initialized = 0;
    hca->reset_required = 0;
}
