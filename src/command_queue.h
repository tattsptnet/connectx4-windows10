#ifndef CONNECTX4_COMMAND_QUEUE_H
#define CONNECTX4_COMMAND_QUEUE_H

#include <stddef.h>
#include <stdint.h>

enum {
    ConnectX4CommandPageSize = 4096,
    ConnectX4MailboxStride = 1024,
    ConnectX4MailboxCount = 8,
    ConnectX4MailboxBytes = ConnectX4MailboxStride * ConnectX4MailboxCount,
    ConnectX4CommandLimit = 16 + 512 * ConnectX4MailboxCount
};

typedef enum ConnectX4QueueStatus {
    ConnectX4QueueOk,
    ConnectX4QueueBadArgument,
    ConnectX4QueueUnsupportedGeometry,
    ConnectX4QueueBusy,
    ConnectX4QueueTimedOut,
    ConnectX4QueueDeliveryError,
    ConnectX4QueueTokenMismatch,
    ConnectX4QueueExistingAddress,
    ConnectX4QueueAddressMismatch
} ConnectX4QueueStatus;

typedef struct ConnectX4CommandMemory {
    volatile uint8_t *descriptor;
    uint8_t *input_mailboxes;
    uint8_t *output_mailboxes;
    uint64_t input_dma;
    uint64_t output_dma;
    int mailbox_checksums;
} ConnectX4CommandMemory;

/* Geometry comes from the low byte of CMDQ_ADDR_L_SZ. Uses slot zero. */
ConnectX4QueueStatus ConnectX4CheckGeometry(uint8_t geometry);
ConnectX4QueueStatus ConnectX4ValidateCommandWindow(
    uint32_t high, uint32_t low, int require_quiescent);
int ConnectX4CommandWindowHasAddress(uint32_t high, uint32_t low);
ConnectX4QueueStatus ConnectX4VerifyCommandAddress(
    uint32_t high, uint32_t low, uint64_t expected);

/*
 * Memory is coherent device DMA memory, and each mailbox area has
 * ConnectX4MailboxBytes bytes. The caller serializes access and orders
 * writes before ringing the doorbell. The tag must be nonzero.
 */
ConnectX4QueueStatus ConnectX4PrepareCommand(
    const ConnectX4CommandMemory *memory, uint8_t tag,
    const uint8_t *input, size_t input_size, size_t output_size);

int ConnectX4CommandOwnedByDevice(const ConnectX4CommandMemory *memory);

/*
 * Order DMA reads after observing the returned owner bit.
 * A delivery error is distinct from firmware status in the output.
 */
ConnectX4QueueStatus ConnectX4ReadCommand(
    const ConnectX4CommandMemory *memory, uint8_t tag,
    uint8_t *output, size_t output_size, uint8_t *delivery_status);

#endif
