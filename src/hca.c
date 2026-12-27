#include "hca.h"

enum {
    HeaderBytes = 16,
    QueryPages = 0x107,
    ManagePages = 0x108,
    Give = 1,
    Reclaim = 2,
    PageBytes = 4096,
    OpModOffset = 6,
    FunctionOffset = 10,
    PageCountOffset = 12,
    ReturnedCountOffset = 8
};

static void StoreBe(uint8_t *bytes, size_t count, uint64_t value)
{
    while (count != 0) {
        bytes[--count] = (uint8_t)value;
        value >>= 8;
    }
}

static uint64_t LoadBe(const uint8_t *bytes, size_t count)
{
    uint64_t value = 0;
    for (size_t byte = 0; byte < count; ++byte) {
        value = (value << 8) | bytes[byte];
    }
    return value;
}

static int ValidPageAddress(uint64_t address)
{
    return address != 0 && (address & (PageBytes - 1)) == 0;
}

ConnectX4HcaStatus ConnectX4ExecuteHcaCommand(ConnectX4Hca *hca,
    uint16_t opcode, uint8_t *input, size_t input_size,
    uint8_t *output, size_t output_size)
{
    size_t received = 0;

    if (hca == NULL || hca->command == NULL || input == NULL ||
        input_size < 8 || output == NULL || output_size < 8) {
        return ConnectX4HcaInvalidArgument;
    }
    StoreBe(input, 2, opcode);
    hca->last_opcode = opcode;
    hca->last_firmware_status = 0;
    hca->last_syndrome = 0;
    if (hca->command(hca->context, input, input_size, output, output_size,
                     &received) != 0) {
        return ConnectX4HcaTransportError;
    }
    if (received < 8 || received > output_size) {
        return ConnectX4HcaInvalidReply;
    }
    hca->last_firmware_status = output[0];
    hca->last_syndrome = (uint32_t)LoadBe(output + 4, 4);
    if (hca->last_firmware_status != 0) {
        return ConnectX4HcaFirmwareError;
    }
    return received == output_size ? ConnectX4HcaOk : ConnectX4HcaInvalidReply;
}

ConnectX4HcaStatus ConnectX4RunHcaAction(ConnectX4Hca *hca,
                                        ConnectX4HcaAction action)
{
    uint8_t input[HeaderBytes] = {0};
    uint8_t output[HeaderBytes] = {0};

    switch (action) {
    case ConnectX4EnableHca:
    case ConnectX4DisableHca:
    case ConnectX4TeardownHca:
    case ConnectX4InitializeHca:
        break;
    default:
        return ConnectX4HcaInvalidArgument;
    }
    return ConnectX4ExecuteHcaCommand(
        hca, (uint16_t)action, input, sizeof(input), output, sizeof(output));
}

ConnectX4HcaStatus ConnectX4QueryPages(ConnectX4Hca *hca,
    ConnectX4PagePhase phase, ConnectX4PageRequest *request)
{
    uint8_t input[HeaderBytes] = {0};
    uint8_t output[HeaderBytes] = {0};
    ConnectX4HcaStatus status;
    uint32_t count;

    if (request == NULL || phase < ConnectX4BootPages ||
        phase > ConnectX4RegularPages) {
        return ConnectX4HcaInvalidArgument;
    }
    StoreBe(input + OpModOffset, 2, phase);
    status = ConnectX4ExecuteHcaCommand(
        hca, QueryPages, input, sizeof(input), output, sizeof(output));
    if (status != ConnectX4HcaOk) {
        return status;
    }
    if ((output[8] & 0x80) != 0) {
        return ConnectX4HcaInvalidReply;
    }
    request->function = (uint16_t)LoadBe(output + FunctionOffset, 2);
    count = (uint32_t)LoadBe(output + PageCountOffset, 4);
    request->count = count <= INT32_MAX ? (int32_t)count
                                      : -1 - (int32_t)(UINT32_MAX - count);
    return ConnectX4HcaOk;
}

ConnectX4HcaStatus ConnectX4GivePages(ConnectX4Hca *hca, uint16_t function,
    const uint64_t *addresses, size_t count)
{
    uint8_t input[HeaderBytes + ConnectX4PageBatch * 8] = {0};
    uint8_t output[HeaderBytes] = {0};

    if (addresses == NULL || count == 0 || count > ConnectX4PageBatch) {
        return ConnectX4HcaInvalidArgument;
    }
    StoreBe(input + OpModOffset, 2, Give);
    StoreBe(input + FunctionOffset, 2, function);
    StoreBe(input + PageCountOffset, 4, count);
    for (size_t page = 0; page < count; ++page) {
        if (!ValidPageAddress(addresses[page])) {
            return ConnectX4HcaInvalidArgument;
        }
        StoreBe(input + HeaderBytes + page * 8, 8, addresses[page]);
    }
    return ConnectX4ExecuteHcaCommand(
        hca, ManagePages, input, HeaderBytes + count * 8, output, sizeof(output));
}

ConnectX4HcaStatus ConnectX4ReclaimPages(ConnectX4Hca *hca, uint16_t function,
    uint64_t *addresses, size_t capacity, size_t *count)
{
    uint8_t input[HeaderBytes] = {0};
    uint8_t output[HeaderBytes + ConnectX4PageBatch * 8] = {0};
    size_t returned;
    ConnectX4HcaStatus status;

    if (addresses == NULL || count == NULL || capacity == 0 ||
        capacity > ConnectX4PageBatch) {
        return ConnectX4HcaInvalidArgument;
    }
    *count = 0;
    StoreBe(input + OpModOffset, 2, Reclaim);
    StoreBe(input + FunctionOffset, 2, function);
    StoreBe(input + PageCountOffset, 4, capacity);
    status = ConnectX4ExecuteHcaCommand(
        hca, ManagePages, input, sizeof(input), output, HeaderBytes + capacity * 8);
    if (status != ConnectX4HcaOk) {
        return status;
    }
    returned = (size_t)LoadBe(output + ReturnedCountOffset, 4);
    if (returned > capacity) {
        return ConnectX4HcaInvalidReply;
    }
    for (size_t page = 0; page < returned; ++page) {
        if (!ValidPageAddress(LoadBe(output + HeaderBytes + page * 8, 8))) {
            return ConnectX4HcaInvalidReply;
        }
    }
    for (size_t page = 0; page < returned; ++page) {
        addresses[page] = LoadBe(output + HeaderBytes + page * 8, 8);
    }
    *count = returned;
    return ConnectX4HcaOk;
}

ConnectX4HcaStatus ConnectX4RejectPageRequest(ConnectX4Hca *hca, uint16_t function)
{
    uint8_t input[HeaderBytes] = {0};
    uint8_t output[HeaderBytes] = {0};

    StoreBe(input + FunctionOffset, 2, function);
    return ConnectX4ExecuteHcaCommand(
        hca, ManagePages, input, sizeof(input), output, sizeof(output));
}
