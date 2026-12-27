#include "ethernet_ring.h"
#include "connectx_bytes.h"

enum {
    SendOpcode = 0x0A,
    SendSegments = 4,
    CompleteEachSend = 2 << 2,
    EthernetInlineLengthOffset = 28,
    EthernetInlineDataOffset = 30,
    SendDataOffset = 48,
    CompletionLengthOffset = 44,
    ErrorVendorSyndromeOffset = 54,
    ErrorSyndromeOffset = 55,
    CompletionWorkIdOffset = 60,
    CompletionOpcodeOffset = 63,
    RequestCompleted = 0,
    ReceiveSendCompleted = 2,
    RequestError = 13,
    ReceiveError = 14,
    InvalidCompletion = 15
};

static void WriteDataSegment(volatile uint8_t *segment, uint32_t local_key,
                             uint64_t dma, size_t length)
{
    ConnectX4WriteBe(segment, 4, length);
    ConnectX4WriteBe(segment + 4, 4, local_key);
    ConnectX4WriteBe(segment + 8, 8, dma);
}

int ConnectX4BuildSend(volatile uint8_t *entry, uint16_t work_id, uint32_t sq,
                      uint32_t local_key, uint64_t dma,
                      const uint8_t *frame, size_t length)
{
    if (entry == NULL || frame == NULL || sq > 0xFFFFFFu || dma == 0 ||
        length < ConnectX4MinWireFrame || length > ConnectX4FrameCapacity ||
        dma > UINT64_MAX - (length - 1)) {
        return 0;
    }
    for (size_t byte = 0; byte < ConnectX4TxEntryBytes; ++byte) {
        entry[byte] = 0;
    }
    ConnectX4WriteBe(entry, 4, (uint32_t)work_id << 8 | SendOpcode);
    ConnectX4WriteBe(entry + 4, 4, sq << 8 | SendSegments);
    entry[11] = CompleteEachSend;
    ConnectX4WriteBe(entry + EthernetInlineLengthOffset, 2, ConnectX4TxInlineBytes);
    for (size_t byte = 0; byte < ConnectX4TxInlineBytes; ++byte) {
        entry[EthernetInlineDataOffset + byte] = frame[byte];
    }
    WriteDataSegment(entry + SendDataOffset, local_key, dma + ConnectX4TxInlineBytes,
                     length - ConnectX4TxInlineBytes);
    return 1;
}

int ConnectX4BuildReceive(volatile uint8_t *entry, uint32_t local_key, uint64_t dma)
{
    if (entry == NULL || dma == 0 || dma > UINT64_MAX - (ConnectX4FrameCapacity - 1)) {
        return 0;
    }
    WriteDataSegment(entry, local_key, dma, ConnectX4FrameCapacity);
    return 1;
}

static const volatile uint8_t *CompletionAt(const volatile uint8_t *ring,
                                            uint32_t consumer)
{
    return ring + (consumer % ConnectX4EthernetSlots) * ConnectX4CqEntryBytes;
}

void ConnectX4ResetCompletions(volatile uint8_t *ring)
{
    for (size_t byte = 0; byte < ConnectX4EthernetSlots * ConnectX4CqEntryBytes; ++byte) {
        ring[byte] = 0xFF;
    }
}

int ConnectX4CompletionOwned(const volatile uint8_t *ring, uint32_t consumer)
{
    uint8_t marker = CompletionAt(ring, consumer)[CompletionOpcodeOffset];
    int owner = (int)((consumer / ConnectX4EthernetSlots) & 1);

    return (marker >> 4) != InvalidCompletion && (marker & 1) == owner;
}

ConnectX4CompletionStatus ConnectX4ReadCompletion(const volatile uint8_t *ring,
    uint32_t consumer, int receive, ConnectX4Completion *completion)
{
    const volatile uint8_t *entry;
    int opcode;

    if (!ConnectX4CompletionOwned(ring, consumer)) {
        return ConnectX4CompletionPending;
    }
    entry = CompletionAt(ring, consumer);
    opcode = entry[CompletionOpcodeOffset] >> 4;
    *completion = (ConnectX4Completion){0};
    completion->work_id = (uint16_t)ConnectX4ReadBe(entry + CompletionWorkIdOffset, 2);
    if (opcode == (receive ? ReceiveError : RequestError)) {
        completion->syndrome = entry[ErrorSyndromeOffset];
        completion->vendor_syndrome = entry[ErrorVendorSyndromeOffset];
        return ConnectX4CompletionError;
    }
    if (opcode != (receive ? ReceiveSendCompleted : RequestCompleted)) {
        return ConnectX4CompletionMalformed;
    }
    if (receive) {
        uint64_t length = ConnectX4ReadBe(entry + CompletionLengthOffset, 4);
        if (length < 14 || length > ConnectX4FrameCapacity) {
            return ConnectX4CompletionMalformed;
        }
        completion->length = (uint16_t)length;
    }
    return ConnectX4CompletionSuccess;
}
