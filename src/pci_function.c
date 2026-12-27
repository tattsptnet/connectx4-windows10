#include "pci_function.h"

#include <initguid.h>
#include <stdint.h>
#include <wdmguid.h>

enum {
    PciConfigSpace = 0,
    MellanoxVendorId = 0x15B3,
    ConnectX4DeviceId = 0x1013,
    ConnectX4SubsystemId = 0x000815B3,
    PciCommandOffset = 0x04,
    PciMemorySpaceEnable = 0x02,
    PciBusMasterEnable = 0x04,
    PciBar0Offset = 0x10,
    PciSubsystemOffset = 0x2C
};

static BOOLEAN ResetUnavailable(NTSTATUS status)
{
    return status == STATUS_NOT_SUPPORTED || status == STATUS_NOT_IMPLEMENTED ||
           status == STATUS_INVALID_DEVICE_REQUEST;
}

static void ReleaseResetInterface(DEVICE_RESET_INTERFACE_STANDARD *reset)
{
    if (reset->InterfaceDereference != NULL) {
        reset->InterfaceDereference(reset->Context);
    }
    NdisZeroMemory(reset, sizeof(*reset));
}

static NTSTATUS StopPnpCompletion(PDEVICE_OBJECT device, PIRP irp, PVOID context)
{
    UNREFERENCED_PARAMETER(device);
    UNREFERENCED_PARAMETER(irp);
    KeSetEvent((PKEVENT)context, IO_NO_INCREMENT, FALSE);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

static NTSTATUS QueryReset(PDEVICE_OBJECT lower, DEVICE_RESET_INTERFACE_STANDARD *reset)
{
    KEVENT event;
    PIRP irp = IoAllocateIrp(lower->StackSize, FALSE);
    PIO_STACK_LOCATION stack;
    NTSTATUS status;

    if (irp == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }
    KeInitializeEvent(&event, NotificationEvent, FALSE);
    irp->IoStatus.Status = STATUS_NOT_SUPPORTED;
    stack = IoGetNextIrpStackLocation(irp);
    stack->MajorFunction = IRP_MJ_PNP;
    stack->MinorFunction = IRP_MN_QUERY_INTERFACE;
    stack->Parameters.QueryInterface.InterfaceType = &GUID_DEVICE_RESET_INTERFACE_STANDARD;
    stack->Parameters.QueryInterface.Size = sizeof(*reset);
    stack->Parameters.QueryInterface.Version = DEVICE_RESET_INTERFACE_VERSION_1;
    stack->Parameters.QueryInterface.Interface = (PINTERFACE)reset;
    stack->Parameters.QueryInterface.InterfaceSpecificData = NULL;
    IoSetCompletionRoutine(irp, StopPnpCompletion, &event, TRUE, TRUE, TRUE);
    status = IoCallDriver(lower, irp);
    if (status == STATUS_PENDING) {
        KeWaitForSingleObject(&event, Executive, KernelMode, FALSE, NULL);
    }
    status = irp->IoStatus.Status;
    IoFreeIrp(irp);
    return status;
}

NTSTATUS ConnectX4OpenPciFunction(NDIS_HANDLE adapter, ConnectX4PciFunction *function)
{
    PDEVICE_OBJECT lower = NULL;
    PCM_RESOURCE_LIST raw = NULL;
    PCM_RESOURCE_LIST translated = NULL;
    ULONG ids;
    ULONG subsystem;
    ULONG bars[2];
    uint64_t address;
    NTSTATUS status;
    const CM_PARTIAL_RESOURCE_LIST *raw_list;
    const CM_PARTIAL_RESOURCE_LIST *translated_list;

    NdisZeroMemory(function, sizeof(*function));
    function->reset_query_status = STATUS_NOT_SUPPORTED;
    function->startup_reset_status = STATUS_NOT_SUPPORTED;
    if (NdisMGetBusData(adapter, PciConfigSpace, 0, &ids, sizeof(ids)) != sizeof(ids) ||
        ids != ((ULONG)ConnectX4DeviceId << 16 | MellanoxVendorId) ||
        NdisMGetBusData(adapter, PciConfigSpace, PciSubsystemOffset, &subsystem,
                        sizeof(subsystem)) != sizeof(subsystem) ||
        subsystem != ConnectX4SubsystemId ||
        NdisMGetBusData(adapter, PciConfigSpace, PciBar0Offset, bars, sizeof(bars)) !=
            sizeof(bars) || (bars[0] & 1) != 0) {
        return STATUS_NO_SUCH_DEVICE;
    }
    address = bars[0] & ~UINT64_C(0xF);
    if ((bars[0] & 6) == 4) {
        address |= (uint64_t)bars[1] << 32;
    }

    NdisMGetDeviceProperty(adapter, NULL, NULL, &lower, &raw, &translated);
    if (address == 0 || lower == NULL || raw == NULL || translated == NULL ||
        raw->Count != 1 || translated->Count != 1) {
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }
    raw_list = &raw->List[0].PartialResourceList;
    translated_list = &translated->List[0].PartialResourceList;
    if (raw_list->Count != translated_list->Count) {
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }
    for (ULONG index = 0; index < raw_list->Count; ++index) {
        const CM_PARTIAL_RESOURCE_DESCRIPTOR *resource = &raw_list->PartialDescriptors[index];
        const CM_PARTIAL_RESOURCE_DESCRIPTOR *mapped = &translated_list->PartialDescriptors[index];
        if (resource->Type == CmResourceTypeMemory && mapped->Type == CmResourceTypeMemory &&
            (uint64_t)resource->u.Memory.Start.QuadPart == address) {
            function->bar0 = *mapped;
            break;
        }
    }
    if (function->bar0.Type != CmResourceTypeMemory) {
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }
    status = QueryReset(lower, &function->reset);
    function->reset_query_status = status;
    if (!NT_SUCCESS(status)) {
        NdisZeroMemory(&function->reset, sizeof(function->reset));
        return ResetUnavailable(status) ? STATUS_SUCCESS : status;
    }
    function->reset_interface_size = function->reset.Size;
    function->reset_interface_version = function->reset.Version;
    if (function->reset.Version != DEVICE_RESET_INTERFACE_VERSION_1 ||
        function->reset.Size < RTL_SIZEOF_THROUGH_FIELD(
            DEVICE_RESET_INTERFACE_STANDARD, SupportedResetTypes) ||
        function->reset.InterfaceDereference == NULL) {
        /* An unusable optional interface cannot establish DMA quiescence. */
        ReleaseResetInterface(&function->reset);
        function->reset_query_status = STATUS_DEVICE_CONFIGURATION_ERROR;
        return STATUS_SUCCESS;
    }
    if (function->reset.DeviceReset == NULL ||
        (function->reset.SupportedResetTypes & (1u << FunctionLevelDeviceReset)) == 0) {
        ReleaseResetInterface(&function->reset);
        function->reset_query_status = STATUS_NOT_SUPPORTED;
    }
    return STATUS_SUCCESS;
}

NTSTATUS ConnectX4PreparePciFunction(ConnectX4PciFunction *function, BOOLEAN *was_reset)
{
    NTSTATUS status = ConnectX4ResetPciFunction(function);

    function->startup_reset_status = status;
    *was_reset = status == STATUS_SUCCESS;
    if (*was_reset || ResetUnavailable(status)) {
        return STATUS_SUCCESS;
    }
    return NT_SUCCESS(status) ? STATUS_DEVICE_NOT_READY : status;
}

NTSTATUS ConnectX4CheckPciDma(NDIS_HANDLE adapter)
{
    USHORT command = 0;
    const USHORT required = PciMemorySpaceEnable | PciBusMasterEnable;

    if (NdisMGetBusData(adapter, PciConfigSpace, PciCommandOffset,
                       &command, sizeof(command)) != sizeof(command) ||
        command == 0xFFFF) {
        return STATUS_NO_SUCH_DEVICE;
    }
    return (command & required) == required ? STATUS_SUCCESS : STATUS_DEVICE_NOT_READY;
}

void ConnectX4ClosePciFunction(ConnectX4PciFunction *function)
{
    ReleaseResetInterface(&function->reset);
    NdisZeroMemory(function, sizeof(*function));
}

typedef struct ConnectX4ResetWait {
    KEVENT event;
    NTSTATUS status;
} ConnectX4ResetWait;

static void ResetCompletion(NTSTATUS status, PVOID context)
{
    ConnectX4ResetWait *wait = context;
    wait->status = status;
    KeSetEvent(&wait->event, IO_NO_INCREMENT, FALSE);
}

NTSTATUS ConnectX4ResetPciFunction(ConnectX4PciFunction *function)
{
    ConnectX4ResetWait wait;
    FUNCTION_LEVEL_DEVICE_RESET_PARAMETERS parameters = {0};
    NTSTATUS status;

    if (function->reset.DeviceReset == NULL) {
        return STATUS_NOT_SUPPORTED;
    }
    KeInitializeEvent(&wait.event, NotificationEvent, FALSE);
    wait.status = STATUS_UNSUCCESSFUL;
    parameters.Size = sizeof(parameters);
    parameters.DeviceResetCompletion = ResetCompletion;
    parameters.CompletionContext = &wait;
    status = function->reset.DeviceReset(function->reset.Context,
                                        FunctionLevelDeviceReset, 0, &parameters);
    if (status == STATUS_PENDING) {
        KeWaitForSingleObject(&wait.event, Executive, KernelMode, FALSE, NULL);
        status = wait.status;
    }
    return status;
}
