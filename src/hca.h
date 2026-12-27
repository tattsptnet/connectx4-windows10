#ifndef CONNECTX4_HCA_H
#define CONNECTX4_HCA_H

#include "issi.h"

typedef enum ConnectX4HcaStatus {
    ConnectX4HcaOk,
    ConnectX4HcaInvalidArgument,
    ConnectX4HcaTransportError,
    ConnectX4HcaInvalidReply,
    ConnectX4HcaFirmwareError
} ConnectX4HcaStatus;

typedef struct ConnectX4Hca {
    ConnectX4Command command;
    void *context;
    uint16_t last_opcode;
    uint8_t last_firmware_status;
    uint32_t last_syndrome;
} ConnectX4Hca;

/* Writes the opcode and preserves raw firmware status and syndrome. */
ConnectX4HcaStatus ConnectX4ExecuteHcaCommand(ConnectX4Hca *hca,
    uint16_t opcode, uint8_t *input, size_t input_size,
    uint8_t *output, size_t output_size);

typedef enum ConnectX4HcaAction {
    ConnectX4EnableHca = 0x104,
    ConnectX4DisableHca = 0x105,
    ConnectX4InitializeHca = 0x102,
    ConnectX4TeardownHca = 0x103
} ConnectX4HcaAction;

typedef enum ConnectX4PagePhase {
    ConnectX4BootPages = 1,
    ConnectX4InitPages = 2,
    ConnectX4RegularPages = 3
} ConnectX4PagePhase;

typedef struct ConnectX4PageRequest {
    uint16_t function;
    int32_t count;
} ConnectX4PageRequest;

ConnectX4HcaStatus ConnectX4RunHcaAction(ConnectX4Hca *hca,
                                        ConnectX4HcaAction action);
ConnectX4HcaStatus ConnectX4QueryPages(ConnectX4Hca *hca,
    ConnectX4PagePhase phase, ConnectX4PageRequest *request);

/*
 * The caller owns all pages and tracks their addresses by PCI function.
 * On an ambiguous transport failure, retain them until the device is
 * quiesced. Reclaim output must be reconciled with that ownership record
 * before any returned page is freed.
 */
enum { ConnectX4PageBatch = 64 };
ConnectX4HcaStatus ConnectX4GivePages(ConnectX4Hca *hca, uint16_t function,
    const uint64_t *addresses, size_t count);
ConnectX4HcaStatus ConnectX4ReclaimPages(ConnectX4Hca *hca, uint16_t function,
    uint64_t *addresses, size_t capacity, size_t *count);
ConnectX4HcaStatus ConnectX4RejectPageRequest(ConnectX4Hca *hca, uint16_t function);

#endif
