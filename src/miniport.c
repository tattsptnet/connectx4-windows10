#include <ntifs.h>

#include "ethernet_port.h"
#include "ndis_datapath.h"
#include "ndis_oid.h"
#include "pci_function.h"

typedef struct ConnectX4Adapter {
    NDIS_HANDLE handle;
    NDIS_HANDLE dma;
    ConnectX4PciFunction pci;
    ConnectX4NdisResources resources;
    ConnectX4NdisHca hca;
    ConnectX4NdisDataPath data;
    NDIS_SPIN_LOCK lock;
    EX_RUNDOWN_REF indications;
    KEVENT stop;
    HANDLE worker;
    LONG removed;
    BOOLEAN running;
    BOOLEAN paused;
    BOOLEAN fault;
    BOOLEAN link_known;
    ConnectX4EthernetLink link;
} ConnectX4Adapter;

enum {
    WorkBudget = 32,
    PollPeriod100ns = 20000,
    LinkPollInterval = 125,
    FirmwareTimeoutMs = 10000
};

static NDIS_HANDLE driver_handle;
/* Both functions of the adapter share firmware startup resources. */
static KMUTEX startup_mutex;
DRIVER_INITIALIZE DriverEntry;

static BOOLEAN DeviceRemoved(ConnectX4Adapter *adapter)
{
    return InterlockedCompareExchange(&adapter->removed, 0, 0) != 0;
}

static void SetFault(ConnectX4Adapter *adapter)
{
    NdisAcquireSpinLock(&adapter->lock);
    adapter->fault = TRUE;
    NdisReleaseSpinLock(&adapter->lock);
}

static void IndicateLink(ConnectX4Adapter *adapter, const ConnectX4EthernetLink *link)
{
    NDIS_STATUS_INDICATION indication = {0};
    NDIS_LINK_STATE state = {0};

    state.Header.Type = NDIS_OBJECT_TYPE_DEFAULT;
    state.Header.Revision = NDIS_LINK_STATE_REVISION_1;
    state.Header.Size = NDIS_SIZEOF_LINK_STATE_REVISION_1;
    state.MediaConnectState = link->up ? MediaConnectStateConnected :
                                       MediaConnectStateDisconnected;
    state.MediaDuplexState = link->up ? MediaDuplexStateFull : MediaDuplexStateUnknown;
    state.XmitLinkSpeed = link->bits_per_second == 0 ? NDIS_LINK_SPEED_UNKNOWN :
                                                     link->bits_per_second;
    state.RcvLinkSpeed = state.XmitLinkSpeed;
    state.PauseFunctions = NdisPauseFunctionsUnknown;
    indication.Header.Type = NDIS_OBJECT_TYPE_STATUS_INDICATION;
    indication.Header.Revision = NDIS_STATUS_INDICATION_REVISION_1;
    indication.Header.Size = NDIS_SIZEOF_STATUS_INDICATION_REVISION_1;
    indication.SourceHandle = adapter->handle;
    indication.PortNumber = NDIS_DEFAULT_PORT_NUMBER;
    indication.StatusCode = NDIS_STATUS_LINK_STATE;
    indication.StatusBuffer = &state;
    indication.StatusBufferSize = state.Header.Size;
    NdisMIndicateStatusEx(adapter->handle, &indication);
}

static void RefreshLink(ConnectX4Adapter *adapter)
{
    ConnectX4EthernetLink link = {0};
    BOOLEAN changed;
    BOOLEAN indicate;

    NdisAcquireSpinLock(&adapter->lock);
    BOOLEAN fault = adapter->fault;
    NdisReleaseSpinLock(&adapter->lock);
    if (!fault) {
        if (ConnectX4ReadEthernetLink(&adapter->hca.firmware, &link) != ConnectX4HcaOk) {
            SetFault(adapter);
            link = (ConnectX4EthernetLink){0};
        }
    }
    NdisAcquireSpinLock(&adapter->lock);
    changed = !adapter->link_known || adapter->link.up != link.up ||
              adapter->link.bits_per_second != link.bits_per_second;
    adapter->link = link;
    indicate = changed && adapter->running && !DeviceRemoved(adapter) &&
               ExAcquireRundownProtection(&adapter->indications);
    adapter->link_known = TRUE;
    NdisReleaseSpinLock(&adapter->lock);
    if (indicate) {
        IndicateLink(adapter, &link);
        ExReleaseRundownProtection(&adapter->indications);
    }
}

static void PollPackets(ConnectX4Adapter *adapter)
{
    ConnectX4IoResult status;

    NdisAcquireSpinLock(&adapter->lock);
    for (unsigned index = 0; index < WorkBudget && !adapter->fault; ++index) {
        status = ConnectX4PollSend(&adapter->data.io);
        if (status == ConnectX4IoFault) {
            adapter->fault = TRUE;
        }
        if (status != ConnectX4IoDone && status != ConnectX4IoPacketError) {
            break;
        }
    }
    NdisReleaseSpinLock(&adapter->lock);
    for (unsigned index = 0; index < WorkBudget; ++index) {
        size_t length = 0;
        BOOLEAN indicate;

        NdisAcquireSpinLock(&adapter->lock);
        if (adapter->fault || DeviceRemoved(adapter)) {
            NdisReleaseSpinLock(&adapter->lock);
            break;
        }
        status = ConnectX4NdisGetReceive(&adapter->data.packets, &length);
        if (status == ConnectX4IoFault) {
            adapter->fault = TRUE;
        }
        indicate = length != 0 && adapter->running &&
                   ExAcquireRundownProtection(&adapter->indications);
        NdisReleaseSpinLock(&adapter->lock);
        if (indicate) {
            ConnectX4NdisIndicateReceive(&adapter->data.packets, length);
            ExReleaseRundownProtection(&adapter->indications);
        }
        if (status == ConnectX4IoIdle || status == ConnectX4IoFault) {
            break;
        }
    }
}

static void AdapterWorker(PVOID context)
{
    ConnectX4Adapter *adapter = context;
    LARGE_INTEGER delay;
    unsigned link_poll = 0;

    delay.QuadPart = -PollPeriod100ns;
    while (KeWaitForSingleObject(&adapter->stop, Executive, KernelMode,
                                 FALSE, &delay) == STATUS_TIMEOUT) {
        BOOLEAN link_changed = FALSE;
        BOOLEAN fault;
        BOOLEAN link_known;
        if (DeviceRemoved(adapter)) {
            break;
        }
        NdisAcquireSpinLock(&adapter->lock);
        fault = adapter->fault;
        link_known = adapter->link_known;
        NdisReleaseSpinLock(&adapter->lock);
        if (!fault) {
            if (ConnectX4PollNdisEvents(&adapter->data, &adapter->hca,
                                       &link_changed) != ConnectX4HcaOk) {
                SetFault(adapter);
            } else {
                PollPackets(adapter);
            }
        }
        if (link_changed || !link_known || ++link_poll >= LinkPollInterval) {
            RefreshLink(adapter);
            link_poll = 0;
        }
    }
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static void StopWorker(ConnectX4Adapter *adapter)
{
    if (adapter->worker != NULL) {
        KeSetEvent(&adapter->stop, IO_NO_INCREMENT, FALSE);
        (void)ZwWaitForSingleObject(adapter->worker, FALSE, NULL);
        ZwClose(adapter->worker);
        adapter->worker = NULL;
    }
}

static void LogStage(ConnectX4Adapter *adapter, ULONG stage, ULONG status)
{
    NdisWriteErrorLogEntry(adapter->handle, NDIS_ERROR_CODE_HARDWARE_FAILURE,
        18, stage, status, adapter->hca.firmware.last_opcode,
        adapter->hca.firmware.last_firmware_status, adapter->hca.firmware.last_syndrome,
        adapter->hca.issi.opcode, adapter->resources.transport.last_status,
        (ULONG)adapter->pci.reset_query_status, (ULONG)adapter->pci.startup_reset_status,
        adapter->resources.transport.previous_queue_high,
        adapter->resources.transport.previous_queue_low,
        (ULONG)adapter->pci.reset_interface_size,
        (ULONG)adapter->pci.reset_interface_version,
        (ULONG)adapter->resources.transport.last_delivery_status,
        (ULONG)adapter->hca.issi.firmware_status, adapter->hca.issi.firmware_syndrome,
        (ULONG)adapter->hca.startup_pages_requested,
        (ULONG)adapter->hca.startup_pages_in_batch);
}

static BOOLEAN ReleaseHardware(ConnectX4Adapter *adapter)
{
    BOOLEAN quiescent = DeviceRemoved(adapter);
    ConnectX4HcaStatus stop_status = ConnectX4HcaOk;

    if (adapter->resources.bar0 != NULL && !quiescent) {
        if (adapter->data.dma_buffer != NULL && adapter->hca.initialized) {
            (void)ConnectX4SetEthernetAdmin(&adapter->hca.firmware, 0);
            stop_status = ConnectX4StopNdisDataPath(&adapter->data, &adapter->hca);
        }
        if (stop_status == ConnectX4HcaOk && adapter->hca.adapter != NULL) {
            stop_status = ConnectX4StopNdisHca(&adapter->hca);
        }
        if (stop_status == ConnectX4HcaOk && !adapter->resources.transport.unusable) {
            ConnectX4DetachPcieTransport(&adapter->resources.transport);
            quiescent = TRUE;
        } else {
            NTSTATUS reset = ConnectX4ResetPciFunction(&adapter->pci);
            if (reset != STATUS_SUCCESS) {
                LogStage(adapter, 8, (ULONG)reset);
                return FALSE;
            }
            quiescent = TRUE;
        }
    }
    if (quiescent) {
        if (adapter->data.dma_buffer != NULL) {
            ConnectX4FreeNdisDataPathAfterQuiesce(&adapter->data);
        }
        if (adapter->hca.adapter != NULL) {
            ConnectX4FreeNdisHcaAfterQuiesce(&adapter->hca);
        }
    }
    ConnectX4ReleaseNdisResources(&adapter->resources);
    if (adapter->dma != NULL) {
        NdisMDeregisterScatterGatherDma(adapter->dma);
        adapter->dma = NULL;
    }
    ConnectX4ClosePciFunction(&adapter->pci);
    return TRUE;
}

static void DestroyAdapter(ConnectX4Adapter *adapter)
{
    StopWorker(adapter);
    if (ReleaseHardware(adapter)) {
        NdisFreeSpinLock(&adapter->lock);
        NdisFreeMemory(adapter, 0, 0);
    }
}

static void ProcessUnusedScatterGather(PDEVICE_OBJECT device, PVOID reserved,
                                       PSCATTER_GATHER_LIST list, PVOID context)
{
    UNREFERENCED_PARAMETER(device);
    UNREFERENCED_PARAMETER(reserved);
    UNREFERENCED_PARAMETER(list);
    UNREFERENCED_PARAMETER(context);
    NT_ASSERT(FALSE);
}

static NDIS_STATUS RegisterAttributes(ConnectX4Adapter *adapter)
{
    NDIS_MINIPORT_ADAPTER_REGISTRATION_ATTRIBUTES attributes = {0};

    attributes.Header.Type = NDIS_OBJECT_TYPE_MINIPORT_ADAPTER_REGISTRATION_ATTRIBUTES;
    attributes.Header.Revision = NDIS_MINIPORT_ADAPTER_REGISTRATION_ATTRIBUTES_REVISION_1;
    attributes.Header.Size = NDIS_SIZEOF_MINIPORT_ADAPTER_REGISTRATION_ATTRIBUTES_REVISION_1;
    attributes.MiniportAdapterContext = adapter;
    attributes.AttributeFlags = NDIS_MINIPORT_ATTRIBUTES_HARDWARE_DEVICE |
                                NDIS_MINIPORT_ATTRIBUTES_BUS_MASTER |
                                NDIS_MINIPORT_ATTRIBUTES_SURPRISE_REMOVE_OK;
    attributes.InterfaceType = NdisInterfacePci;
    return NdisMSetMiniportAttributes(adapter->handle,
        (PNDIS_MINIPORT_ADAPTER_ATTRIBUTES)&attributes);
}

static NDIS_STATUS RegisterEthernet(ConnectX4Adapter *adapter)
{
    NDIS_MINIPORT_ADAPTER_GENERAL_ATTRIBUTES attributes = {0};

    attributes.Header.Type = NDIS_OBJECT_TYPE_MINIPORT_ADAPTER_GENERAL_ATTRIBUTES;
    attributes.Header.Revision = NDIS_MINIPORT_ADAPTER_GENERAL_ATTRIBUTES_REVISION_2;
    attributes.Header.Size = NDIS_SIZEOF_MINIPORT_ADAPTER_GENERAL_ATTRIBUTES_REVISION_2;
    attributes.MediaType = NdisMedium802_3;
    attributes.PhysicalMediumType = NdisPhysicalMedium802_3;
    attributes.MtuSize = ConnectX4EthernetMtu;
    attributes.MaxXmitLinkSpeed = UINT64_C(100000000000);
    attributes.MaxRcvLinkSpeed = attributes.MaxXmitLinkSpeed;
    attributes.XmitLinkSpeed = NDIS_LINK_SPEED_UNKNOWN;
    attributes.RcvLinkSpeed = NDIS_LINK_SPEED_UNKNOWN;
    attributes.MediaConnectState = MediaConnectStateUnknown;
    attributes.MediaDuplexState = MediaDuplexStateUnknown;
    attributes.LookaheadSize = ConnectX4EthernetMtu;
    attributes.MacOptions = NDIS_MAC_OPTION_COPY_LOOKAHEAD_DATA |
                            NDIS_MAC_OPTION_TRANSFERS_NOT_PEND;
    attributes.SupportedPacketFilters = ConnectX4SupportedFilters;
    attributes.MaxMulticastListSize = ConnectX4MulticastCapacity;
    attributes.MacAddressLength = ConnectX4MacBytes;
    NdisMoveMemory(attributes.PermanentMacAddress, adapter->data.packets.mac, ConnectX4MacBytes);
    NdisMoveMemory(attributes.CurrentMacAddress, adapter->data.packets.mac, ConnectX4MacBytes);
    attributes.AccessType = NET_IF_ACCESS_BROADCAST;
    attributes.DirectionType = NET_IF_DIRECTION_SENDRECEIVE;
    attributes.ConnectionType = NET_IF_CONNECTION_DEDICATED;
    attributes.IfType = IF_TYPE_ETHERNET_CSMACD;
    attributes.IfConnectorPresent = TRUE;
    attributes.SupportedStatistics = NDIS_STATISTICS_XMIT_OK_SUPPORTED |
        NDIS_STATISTICS_RCV_OK_SUPPORTED | NDIS_STATISTICS_XMIT_ERROR_SUPPORTED |
        NDIS_STATISTICS_RCV_ERROR_SUPPORTED;
    attributes.SupportedPauseFunctions = NdisPauseFunctionsUnknown;
    attributes.SupportedOidList = (PNDIS_OID)ConnectX4Oids;
    attributes.SupportedOidListLength = ConnectX4OidsBytes;
    return NdisMSetMiniportAttributes(adapter->handle,
        (PNDIS_MINIPORT_ADAPTER_ATTRIBUTES)&attributes);
}

static NDIS_STATUS Initialize(NDIS_HANDLE handle, NDIS_HANDLE context,
                               PNDIS_MINIPORT_INIT_PARAMETERS parameters)
{
    ConnectX4Adapter *adapter;
    NDIS_SG_DMA_DESCRIPTION dma = {0};
    NDIS_STATUS status;
    NTSTATUS nt_status;
    ULONG stage = 1;
    BOOLEAN was_reset = FALSE;
    BOOLEAN startup_locked = FALSE;
    OBJECT_ATTRIBUTES thread_attributes;

    UNREFERENCED_PARAMETER(context);
    UNREFERENCED_PARAMETER(parameters);
    adapter = NdisAllocateMemoryWithTagPriority(handle, sizeof(*adapter),
                                                'a4cM', NormalPoolPriority);
    if (adapter == NULL) {
        return NDIS_STATUS_RESOURCES;
    }
    NdisZeroMemory(adapter, sizeof(*adapter));
    adapter->handle = handle;
    adapter->paused = TRUE;
    NdisAllocateSpinLock(&adapter->lock);
    ExInitializeRundownProtection(&adapter->indications);
    ExWaitForRundownProtectionRelease(&adapter->indications);
    KeInitializeEvent(&adapter->stop, NotificationEvent, FALSE);
    status = RegisterAttributes(adapter);
    if (status != NDIS_STATUS_SUCCESS) {
        goto failed;
    }
    KeWaitForSingleObject(&startup_mutex, Executive, KernelMode, FALSE, NULL);
    startup_locked = TRUE;
    stage = 2;
    nt_status = ConnectX4OpenPciFunction(handle, &adapter->pci);
    if (NT_SUCCESS(nt_status)) {
        nt_status = ConnectX4PreparePciFunction(&adapter->pci, &was_reset);
    }
    if (!NT_SUCCESS(nt_status)) {
        status = (NDIS_STATUS)nt_status;
        goto failed;
    }
    stage = 3;
    dma.Header.Type = NDIS_OBJECT_TYPE_SG_DMA_DESCRIPTION;
    dma.Header.Revision = NDIS_SG_DMA_DESCRIPTION_REVISION_1;
    dma.Header.Size = NDIS_SIZEOF_SG_DMA_DESCRIPTION_REVISION_1;
    dma.Flags = 0;
    dma.MaximumPhysicalMapping = ConnectX4FrameCapacity;
    dma.ProcessSGListHandler = ProcessUnusedScatterGather;
    status = NdisMRegisterScatterGatherDma(handle, &dma, &adapter->dma);
    if (status != NDIS_STATUS_SUCCESS) {
        goto failed;
    }
    nt_status = ConnectX4CheckPciDma(handle);
    if (!NT_SUCCESS(nt_status)) {
        status = (NDIS_STATUS)nt_status;
        goto failed;
    }
    stage = 4;
    status = ConnectX4AllocateNdisResources(&adapter->resources, handle,
        &adapter->pci.bar0, FirmwareTimeoutMs, !was_reset);
    if (status != NDIS_STATUS_SUCCESS) {
        goto failed;
    }
    stage = 5;
    if (ConnectX4BootNdisHca(&adapter->hca, &adapter->resources,
                            &adapter->resources.transport) != ConnectX4HcaOk) {
        status = NDIS_STATUS_ADAPTER_NOT_READY;
        goto failed;
    }
    stage = 6;
    status = ConnectX4StartNdisDataPath(&adapter->data, &adapter->resources, &adapter->hca);
    if (status != NDIS_STATUS_SUCCESS) {
        goto failed;
    }
    if (ConnectX4SetEthernetAdmin(&adapter->hca.firmware, 1) != ConnectX4HcaOk) {
        status = NDIS_STATUS_ADAPTER_NOT_READY;
        goto failed;
    }
    KeReleaseMutex(&startup_mutex, FALSE);
    startup_locked = FALSE;
    stage = 7;
    status = RegisterEthernet(adapter);
    if (status != NDIS_STATUS_SUCCESS) {
        goto failed;
    }
    InitializeObjectAttributes(&thread_attributes, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    nt_status = PsCreateSystemThread(&adapter->worker, SYNCHRONIZE, &thread_attributes,
                                     NULL, NULL, AdapterWorker, adapter);
    if (!NT_SUCCESS(nt_status)) {
        status = (NDIS_STATUS)nt_status;
        goto failed;
    }
    return NDIS_STATUS_SUCCESS;

failed:
    LogStage(adapter, stage, status);
    DestroyAdapter(adapter);
    if (startup_locked) {
        KeReleaseMutex(&startup_mutex, FALSE);
    }
    return status;
}

static void Halt(NDIS_HANDLE context, NDIS_HALT_ACTION action)
{
    ConnectX4Adapter *adapter = context;

    if (action == NdisHaltDeviceSurpriseRemoved) {
        InterlockedExchange(&adapter->removed, 1);
    }
    DestroyAdapter(adapter);
}

static NDIS_STATUS Pause(NDIS_HANDLE context, PNDIS_MINIPORT_PAUSE_PARAMETERS parameters)
{
    ConnectX4Adapter *adapter = context;

    UNREFERENCED_PARAMETER(parameters);
    NdisAcquireSpinLock(&adapter->lock);
    adapter->running = FALSE;
    adapter->link_known = FALSE;
    NdisReleaseSpinLock(&adapter->lock);
    ExWaitForRundownProtectionRelease(&adapter->indications);
    adapter->paused = TRUE;
    return NDIS_STATUS_SUCCESS;
}

static NDIS_STATUS Restart(NDIS_HANDLE context, PNDIS_MINIPORT_RESTART_PARAMETERS parameters)
{
    ConnectX4Adapter *adapter = context;
    NDIS_STATUS status;

    UNREFERENCED_PARAMETER(parameters);
    NdisAcquireSpinLock(&adapter->lock);
    if (!adapter->fault && !DeviceRemoved(adapter)) {
        if (adapter->paused) {
            ExReInitializeRundownProtection(&adapter->indications);
            adapter->paused = FALSE;
        }
        adapter->link_known = FALSE;
        adapter->running = TRUE;
        status = NDIS_STATUS_SUCCESS;
    } else {
        status = NDIS_STATUS_DEVICE_FAILED;
    }
    NdisReleaseSpinLock(&adapter->lock);
    return status;
}

static void Send(NDIS_HANDLE context, PNET_BUFFER_LIST lists, NDIS_PORT_NUMBER port,
                 ULONG flags)
{
    ConnectX4Adapter *adapter = context;
    ULONG completion_flags = 0;

    UNREFERENCED_PARAMETER(port);
    NdisAcquireSpinLock(&adapter->lock);
    for (PNET_BUFFER_LIST list = lists; list != NULL; list = NET_BUFFER_LIST_NEXT_NBL(list)) {
        NDIS_STATUS status;
        if (DeviceRemoved(adapter) || adapter->fault) {
            status = NDIS_STATUS_DEVICE_FAILED;
        } else if (!adapter->running) {
            status = NDIS_STATUS_PAUSED;
        } else if (adapter->link_known && !adapter->link.up) {
            status = NDIS_STATUS_MEDIA_DISCONNECTED;
        } else {
            status = ConnectX4NdisSendOneList(&adapter->data.packets, list);
        }
        NET_BUFFER_LIST_STATUS(list) = status;
    }
    NdisReleaseSpinLock(&adapter->lock);
    if ((flags & NDIS_SEND_FLAGS_DISPATCH_LEVEL) != 0) {
        completion_flags = NDIS_SEND_COMPLETE_FLAGS_DISPATCH_LEVEL;
    }
    NdisMSendNetBufferListsComplete(adapter->handle, lists, completion_flags);
}

static void Return(NDIS_HANDLE context, PNET_BUFFER_LIST lists, ULONG flags)
{
    UNREFERENCED_PARAMETER(context);
    UNREFERENCED_PARAMETER(lists);
    UNREFERENCED_PARAMETER(flags);
    NT_ASSERT(FALSE); /* Every indication is made with NDIS_RECEIVE_FLAGS_RESOURCES. */
}

static NDIS_STATUS Oid(NDIS_HANDLE context, PNDIS_OID_REQUEST request)
{
    ConnectX4Adapter *adapter = context;
    NDIS_STATUS status;
    NdisAcquireSpinLock(&adapter->lock);
    status = ConnectX4NdisEthernetOid(&adapter->data.packets, request);
    NdisReleaseSpinLock(&adapter->lock);
    return status;
}

static void Cancel(NDIS_HANDLE context, PVOID identifier)
{
    UNREFERENCED_PARAMETER(context);
    UNREFERENCED_PARAMETER(identifier);
}

static void PnpNotify(NDIS_HANDLE context, PNET_DEVICE_PNP_EVENT event)
{
    ConnectX4Adapter *adapter = context;
    if (event->DevicePnPEvent == NdisDevicePnPEventSurpriseRemoved) {
        InterlockedExchange(&adapter->removed, 1);
        KeSetEvent(&adapter->stop, IO_NO_INCREMENT, FALSE);
    }
}

static void Shutdown(NDIS_HANDLE context, NDIS_SHUTDOWN_ACTION action)
{
    ConnectX4Adapter *adapter = context;

    if (action == NdisShutdownPowerOff && KeGetCurrentIrql() == PASSIVE_LEVEL) {
        NdisAcquireSpinLock(&adapter->lock);
        adapter->running = FALSE;
        NdisReleaseSpinLock(&adapter->lock);
        StopWorker(adapter);
        (void)ReleaseHardware(adapter);
    }
}

static void Unload(PDRIVER_OBJECT object)
{
    UNREFERENCED_PARAMETER(object);
    NdisMDeregisterMiniportDriver(driver_handle);
}

NTSTATUS DriverEntry(PDRIVER_OBJECT driver, PUNICODE_STRING registry)
{
    NDIS_MINIPORT_DRIVER_CHARACTERISTICS characteristics = {0};

    KeInitializeMutex(&startup_mutex, 0);
    characteristics.Header.Type = NDIS_OBJECT_TYPE_MINIPORT_DRIVER_CHARACTERISTICS;
    characteristics.Header.Revision = NDIS_MINIPORT_DRIVER_CHARACTERISTICS_REVISION_3;
    characteristics.Header.Size = NDIS_SIZEOF_MINIPORT_DRIVER_CHARACTERISTICS_REVISION_3;
    characteristics.MajorNdisVersion = 6;
    characteristics.MinorNdisVersion = 84;
    characteristics.MajorDriverVersion = 0;
    characteristics.MinorDriverVersion = 1;
    characteristics.InitializeHandlerEx = Initialize;
    characteristics.HaltHandlerEx = Halt;
    characteristics.UnloadHandler = Unload;
    characteristics.PauseHandler = Pause;
    characteristics.RestartHandler = Restart;
    characteristics.OidRequestHandler = Oid;
    characteristics.SendNetBufferListsHandler = Send;
    characteristics.ReturnNetBufferListsHandler = Return;
    characteristics.CancelSendHandler = Cancel;
    characteristics.DevicePnPEventNotifyHandler = PnpNotify;
    characteristics.ShutdownHandlerEx = Shutdown;
    characteristics.CancelOidRequestHandler = Cancel;
    return NdisMRegisterMiniportDriver(driver, registry, NULL,
                                       &characteristics, &driver_handle);
}
