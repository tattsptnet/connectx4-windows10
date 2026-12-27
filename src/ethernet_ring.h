#ifndef CONNECTX4_ETHERNET_RING_H
#define CONNECTX4_ETHERNET_RING_H

#include <stddef.h>
#include <stdint.h>

enum {
    ConnectX4EthernetSlots = 64,
    ConnectX4TxEntryBytes = 64,
    ConnectX4RxEntryBytes = 16,
    ConnectX4CqEntryBytes = 64,
    ConnectX4MinWireFrame = 60,
    ConnectX4FrameCapacity = 2048,
    ConnectX4TxInlineBytes = 16
};

typedef enum ConnectX4CompletionStatus {
    ConnectX4CompletionPending,
    ConnectX4CompletionSuccess,
    ConnectX4CompletionError,
    ConnectX4CompletionMalformed
} ConnectX4CompletionStatus;

typedef struct ConnectX4Completion {
    uint16_t work_id;
    uint16_t length;
    uint8_t syndrome;
    uint8_t vendor_syndrome;
} ConnectX4Completion;

int ConnectX4BuildSend(volatile uint8_t *entry, uint16_t work_id, uint32_t sq,
                       uint32_t local_key, uint64_t dma,
                       const uint8_t *frame, size_t length);

int ConnectX4BuildReceive(volatile uint8_t *entry, uint32_t local_key, uint64_t dma);

/* Call on a new, CPU-owned completion queue before exposing it to the NIC. */
void ConnectX4ResetCompletions(volatile uint8_t *ring);

/* Order reads after observing ownership, then decode a single CQ entry. */
int ConnectX4CompletionOwned(const volatile uint8_t *ring, uint32_t consumer);
ConnectX4CompletionStatus ConnectX4ReadCompletion(const volatile uint8_t *ring,
    uint32_t consumer, int receive, ConnectX4Completion *completion);

#endif
