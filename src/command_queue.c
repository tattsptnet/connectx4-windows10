#include "command_queue.h"
#include "connectx_bytes.h"

enum {
    EntryBytes = 64,
    PcieCommandEntry = 7,
    InputLengthOffset = 4,
    InputAddressOffset = 8,
    InlineInputOffset = 16,
    InlineOutputOffset = 32,
    InlineBytes = 16,
    OutputAddressOffset = 48,
    OutputLengthOffset = 56,
    TokenOffset = 60,
    SignatureOffset = 61,
    OwnershipOffset = 63,
    DeviceOwner = 1,
    MailboxDataBytes = 512,
    MailboxNextOffset = 560,
    MailboxIndexOffset = 568,
    MailboxTokenOffset = 573,
    MailboxControlSignatureOffset = 574,
    MailboxSignatureOffset = 575,
    MailboxBlockBytes = 576,
    NicModeMask = 7 << 8,
    NicModeDisabled = 1 << 8
};

static uint8_t MailboxSignature(const uint8_t *mailbox, size_t first, size_t end)
{
    uint8_t signature = 0xFF;

    for (size_t byte = first; byte < end; ++byte) {
        signature ^= mailbox[byte];
    }
    return signature;
}

static size_t MailboxCount(size_t command_size)
{
    if (command_size <= InlineBytes) {
        return 0;
    }
    return (command_size - InlineBytes + MailboxDataBytes - 1) /
           MailboxDataBytes;
}

static int ValidMailboxes(const uint8_t *area, uint64_t address, size_t count)
{
    return count == 0 ||
           (area != NULL && address != 0 &&
            (address & (MailboxDataBytes - 1)) == 0 &&
            address <= UINT64_MAX - ((count - 1) * ConnectX4MailboxStride +
                                     MailboxBlockBytes - 1));
}

static void PrepareMailboxes(uint8_t *area, uint64_t address, size_t count,
                             uint8_t token, const uint8_t *payload,
                             size_t payload_size, int checksums)
{
    for (size_t block = 0; block < count; ++block) {
        uint8_t *mailbox = area + block * ConnectX4MailboxStride;
        size_t used = payload_size < MailboxDataBytes
                    ? payload_size : MailboxDataBytes;

        for (size_t index = 0; index < MailboxBlockBytes; ++index) {
            mailbox[index] = index < used ? payload[index] : 0;
        }
        if (block + 1 < count) {
            ConnectX4WriteBe(mailbox + MailboxNextOffset, 8,
                             address + (block + 1) * ConnectX4MailboxStride);
        }
        ConnectX4WriteBe(mailbox + MailboxIndexOffset, 4, block);
        mailbox[MailboxTokenOffset] = token;
        if (checksums) {
            mailbox[MailboxControlSignatureOffset] = MailboxSignature(
                mailbox, MailboxDataBytes, MailboxControlSignatureOffset);
            mailbox[MailboxSignatureOffset] = MailboxSignature(
                mailbox, 0, MailboxSignatureOffset);
        }
        if (used != 0) {
            payload += used;
            payload_size -= used;
        }
    }
}

ConnectX4QueueStatus ConnectX4CheckGeometry(uint8_t geometry)
{
    unsigned log_entries = geometry >> 4;
    unsigned log_stride = geometry & 15;

    if (log_entries > 5 || log_stride < 6 ||
        log_entries + log_stride > 12) {
        return ConnectX4QueueUnsupportedGeometry;
    }
    return ConnectX4QueueOk;
}

ConnectX4QueueStatus ConnectX4ValidateCommandWindow(
    uint32_t high, uint32_t low, int require_quiescent)
{
    if (high == UINT32_MAX || low == UINT32_MAX) {
        return ConnectX4QueueDeliveryError;
    }
    if (require_quiescent && ConnectX4CommandWindowHasAddress(high, low) &&
        (low & NicModeMask) != NicModeDisabled) {
        return ConnectX4QueueExistingAddress;
    }
    return ConnectX4CheckGeometry((uint8_t)low);
}

int ConnectX4CommandWindowHasAddress(uint32_t high, uint32_t low)
{
    return high != 0 || (low & 0xFFFFF000u) != 0;
}

ConnectX4QueueStatus ConnectX4VerifyCommandAddress(
    uint32_t high, uint32_t low, uint64_t expected)
{
    uint64_t observed = ((uint64_t)high << 32) | (low & 0xFFFFF000u);

    if (high == UINT32_MAX || low == UINT32_MAX) {
        return ConnectX4QueueDeliveryError;
    }
    return observed == expected ? ConnectX4QueueOk : ConnectX4QueueAddressMismatch;
}

ConnectX4QueueStatus ConnectX4PrepareCommand(
    const ConnectX4CommandMemory *memory, uint8_t tag,
    const uint8_t *input, size_t input_size, size_t output_size)
{
    size_t input_blocks;
    size_t output_blocks;
    size_t inline_input;
    volatile uint8_t *entry;
    uint8_t signature = 0xFF;

    if (memory == NULL || memory->descriptor == NULL || input == NULL ||
        tag == 0 || input_size < 8 || input_size > ConnectX4CommandLimit ||
        output_size < 8 || output_size > ConnectX4CommandLimit) {
        return ConnectX4QueueBadArgument;
    }
    input_blocks = MailboxCount(input_size);
    output_blocks = MailboxCount(output_size);
    if (!ValidMailboxes(memory->input_mailboxes, memory->input_dma, input_blocks) ||
        !ValidMailboxes(memory->output_mailboxes, memory->output_dma, output_blocks)) {
        return ConnectX4QueueBadArgument;
    }
    if (ConnectX4CommandOwnedByDevice(memory)) {
        return ConnectX4QueueBusy;
    }

    inline_input = input_size < InlineBytes ? input_size : InlineBytes;
    PrepareMailboxes(memory->input_mailboxes, memory->input_dma, input_blocks,
                     tag, input + inline_input, input_size - inline_input,
                     memory->mailbox_checksums);
    PrepareMailboxes(memory->output_mailboxes, memory->output_dma, output_blocks,
                     tag, NULL, 0, memory->mailbox_checksums);
    entry = memory->descriptor;
    for (size_t index = 0; index < EntryBytes; ++index) {
        entry[index] = 0;
    }
    entry[0] = PcieCommandEntry;
    ConnectX4WriteBe(entry + InputLengthOffset, 4, input_size);
    ConnectX4WriteBe(entry + OutputLengthOffset, 4, output_size);
    if (input_blocks != 0) {
        ConnectX4WriteBe(entry + InputAddressOffset, 8, memory->input_dma);
    }
    if (output_blocks != 0) {
        ConnectX4WriteBe(entry + OutputAddressOffset, 8, memory->output_dma);
    }
    for (size_t index = 0; index < inline_input; ++index) {
        entry[InlineInputOffset + index] = input[index];
    }
    entry[TokenOffset] = tag;
    entry[OwnershipOffset] = DeviceOwner;
    for (size_t index = 0; index < EntryBytes; ++index) {
        signature ^= entry[index];
    }
    entry[SignatureOffset] = signature;
    return ConnectX4QueueOk;
}

int ConnectX4CommandOwnedByDevice(const ConnectX4CommandMemory *memory)
{
    return (memory->descriptor[OwnershipOffset] & DeviceOwner) != 0;
}

ConnectX4QueueStatus ConnectX4ReadCommand(
    const ConnectX4CommandMemory *memory, uint8_t tag,
    uint8_t *output, size_t output_size, uint8_t *delivery_status)
{
    size_t inline_output;
    const volatile uint8_t *entry;

    if (memory == NULL || memory->descriptor == NULL || tag == 0 ||
        output == NULL || delivery_status == NULL || output_size < 8 ||
        output_size > ConnectX4CommandLimit ||
        !ValidMailboxes(memory->output_mailboxes, memory->output_dma,
                        MailboxCount(output_size))) {
        return ConnectX4QueueBadArgument;
    }
    entry = memory->descriptor;
    *delivery_status = 0;
    if (ConnectX4CommandOwnedByDevice(memory)) {
        return ConnectX4QueueBusy;
    }
    if (entry[TokenOffset] != tag) {
        return ConnectX4QueueTokenMismatch;
    }
    *delivery_status = (uint8_t)(entry[OwnershipOffset] >> 1);
    if (*delivery_status != 0) {
        return ConnectX4QueueDeliveryError;
    }

    inline_output = output_size < InlineBytes ? output_size : InlineBytes;
    for (size_t index = 0; index < inline_output; ++index) {
        output[index] = entry[InlineOutputOffset + index];
    }
    for (size_t index = inline_output; index < output_size; ++index) {
        size_t payload_offset = index - inline_output;
        size_t block = payload_offset / MailboxDataBytes;
        size_t position = payload_offset % MailboxDataBytes;
        output[index] = memory->output_mailboxes[
            block * ConnectX4MailboxStride + position];
    }
    return ConnectX4QueueOk;
}
