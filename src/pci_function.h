#ifndef CONNECTX4_PCI_FUNCTION_H
#define CONNECTX4_PCI_FUNCTION_H

#include <ndis.h>

typedef struct ConnectX4PciFunction {
    DEVICE_RESET_INTERFACE_STANDARD reset;
    CM_PARTIAL_RESOURCE_DESCRIPTOR bar0;
    NTSTATUS reset_query_status;
    NTSTATUS startup_reset_status;
    USHORT reset_interface_size;
    USHORT reset_interface_version;
} ConnectX4PciFunction;

/* Find BAR0 using the raw PCI resource and copy its translated descriptor. */
NTSTATUS ConnectX4OpenPciFunction(NDIS_HANDLE adapter, ConnectX4PciFunction *function);
NTSTATUS ConnectX4PreparePciFunction(ConnectX4PciFunction *function, BOOLEAN *was_reset);
NTSTATUS ConnectX4CheckPciDma(NDIS_HANDLE adapter);
void ConnectX4ClosePciFunction(ConnectX4PciFunction *function);
NTSTATUS ConnectX4ResetPciFunction(ConnectX4PciFunction *function);

#endif
