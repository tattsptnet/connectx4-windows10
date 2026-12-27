#include "hca.h"
#include <assert.h>
#include <string.h>

typedef struct Fixture {
    size_t input_size;
    size_t output_size;
    uint8_t input[32];
    uint8_t output[32];
    size_t received;
    int transport_status;
    unsigned calls;
} Fixture;

static int Command(void *context, const uint8_t *input, size_t input_size,
                   uint8_t *output, size_t capacity, size_t *received)
{
    Fixture *fixture = context;
    ++fixture->calls;
    assert(input_size == fixture->input_size);
    assert(capacity == fixture->output_size);
    assert(memcmp(input, fixture->input, input_size) == 0);
    memcpy(output, fixture->output, capacity);
    *received = fixture->received;
    return fixture->transport_status;
}

int main(void)
{
    Fixture fixture = {16, 16, {1, 4}, {0}, 16};
    ConnectX4Hca hca = {Command, &fixture};
    ConnectX4PageRequest request = {0};
    uint64_t address = UINT64_C(0x123456780000);
    uint64_t returned = 0;
    size_t count = 0;

    assert(ConnectX4RunHcaAction(&hca, ConnectX4EnableHca) == ConnectX4HcaOk);
    fixture.input[1] = 2;
    assert(ConnectX4RunHcaAction(&hca, ConnectX4InitializeHca) == ConnectX4HcaOk);
    fixture.input[1] = 7;
    fixture.input[7] = 1;
    fixture.output[10] = 0x12;
    fixture.output[11] = 0x34;
    fixture.output[15] = 8;
    assert(ConnectX4QueryPages(&hca, ConnectX4BootPages, &request) == ConnectX4HcaOk);
    assert(request.function == 0x1234 && request.count == 8);
    memset(fixture.output + 12, 0xFF, 4);
    assert(ConnectX4QueryPages(&hca, ConnectX4BootPages, &request) == ConnectX4HcaOk);
    assert(request.count == -1);
    fixture.output[0] = 4;
    fixture.output[7] = 0xBC;
    assert(ConnectX4QueryPages(&hca, ConnectX4BootPages, &request) ==
           ConnectX4HcaFirmwareError);
    assert(hca.last_opcode == 0x107 && hca.last_syndrome == 0xBC);
    fixture.transport_status = -1;
    assert(ConnectX4QueryPages(&hca, ConnectX4BootPages, &request) ==
           ConnectX4HcaTransportError);
    fixture.transport_status = 0;
    memset(fixture.output, 0, sizeof(fixture.output));

    fixture.input[1] = 8;
    fixture.input[10] = 0x12;
    fixture.input[11] = 0x34;
    fixture.input[15] = 1;
    fixture.input_size = 24;
    fixture.input[18] = 0x12;
    fixture.input[19] = 0x34;
    fixture.input[20] = 0x56;
    fixture.input[21] = 0x78;
    assert(ConnectX4GivePages(&hca, 0x1234, &address, 1) == ConnectX4HcaOk);
    ++address;
    assert(ConnectX4GivePages(&hca, 0x1234, &address, 1) ==
           ConnectX4HcaInvalidArgument);
    --address;
    fixture.input[7] = 2;
    fixture.input_size = 16;
    fixture.output_size = 24;
    fixture.received = 24;
    fixture.output[11] = 1;
    memcpy(fixture.output + 16, fixture.input + 16, 8);
    assert(ConnectX4ReclaimPages(&hca, 0x1234, &returned, 1, &count) ==
           ConnectX4HcaOk);
    assert(count == 1 && returned == address);
    fixture.output[11] = 2;
    assert(ConnectX4ReclaimPages(&hca, 0x1234, &returned, 1, &count) ==
           ConnectX4HcaInvalidReply && count == 0);
    fixture.output[11] = 1;
    fixture.output[23] = 1;
    assert(ConnectX4ReclaimPages(&hca, 0x1234, &returned, 1, &count) ==
           ConnectX4HcaInvalidReply && count == 0);
    assert(fixture.calls == 10);
    return 0;
}
