#include "ethernet_ring.h"
#include "ethernet_objects.h"
#include "ethernet_port.h"
#include "connectx_bytes.h"
#include <assert.h>
#include <string.h>

static void TestRings(void)
{
    uint8_t send[ConnectX4TxEntryBytes];
    uint8_t receive[ConnectX4RxEntryBytes];
    uint8_t frame[60] = {0};
    uint8_t cq[ConnectX4EthernetSlots * ConnectX4CqEntryBytes];
    ConnectX4Completion result;
    uint64_t address = UINT64_C(0x123456780000);

    frame[0] = 0xC1;
    frame[15] = 0xF1;
    assert(!ConnectX4BuildSend(send, 1, 0x1000000, 0, address, frame, 60));
    assert(!ConnectX4BuildSend(send, 1, 1, 0, address, frame, 59));
    assert(ConnectX4BuildSend(send, 0x5CFF, 0x43210, 0x12345678, address, frame, 60));
    assert(ConnectX4ReadBe(send, 4) == 0x005CFF0A);
    assert(ConnectX4ReadBe(send + 4, 4) == 0x04321004);
    assert(send[11] == 8);
    assert(ConnectX4ReadBe(send + 28, 2) == 16);
    assert(send[30] == 0xC1 && send[45] == 0xF1 && send[46] == 0);
    assert(ConnectX4ReadBe(send + 48, 4) == 44);
    assert(ConnectX4ReadBe(send + 52, 4) == 0x12345678);
    assert(ConnectX4ReadBe(send + 56, 8) == address + 16);
    assert(ConnectX4BuildReceive(receive, 0x12345678, address));
    assert(ConnectX4ReadBe(receive, 4) == 2048);
    assert(ConnectX4ReadBe(receive + 4, 4) == 0x12345678);
    assert(ConnectX4ReadBe(receive + 8, 8) == address);

    ConnectX4ResetCompletions(cq);
    assert(ConnectX4ReadCompletion(cq, 0, 1, &result) == ConnectX4CompletionPending);
    assert(ConnectX4ReadCompletion(cq, 64, 1, &result) == ConnectX4CompletionPending);
    cq[63] = 0x20;
    ConnectX4WriteBe(cq + 44, 4, 1500);
    ConnectX4WriteBe(cq + 60, 2, 0xEE00);
    assert(ConnectX4ReadCompletion(cq, 0, 1, &result) == ConnectX4CompletionSuccess);
    assert(result.length == 1500 && result.work_id == 0xEE00);
    assert(ConnectX4ReadCompletion(cq, 64, 1, &result) == ConnectX4CompletionPending);
    cq[63] = 0x21;
    assert(ConnectX4ReadCompletion(cq, 64, 1, &result) == ConnectX4CompletionSuccess);
    ConnectX4WriteBe(cq + 44, 4, 2049);
    assert(ConnectX4ReadCompletion(cq, 64, 1, &result) == ConnectX4CompletionMalformed);
    cq[54] = 0xFA;
    cq[55] = 0xBB;
    cq[63] = 0xE1;
    assert(ConnectX4ReadCompletion(cq, 64, 1, &result) == ConnectX4CompletionError);
    assert(result.syndrome == 0xBB && result.vendor_syndrome == 0xFA);
    cq[63] = 0;
    assert(ConnectX4ReadCompletion(cq, 0, 0, &result) == ConnectX4CompletionSuccess);
    assert(ConnectX4ReadCompletion(cq, 0, 1, &result) == ConnectX4CompletionMalformed);
}

typedef struct Fixture {
    size_t index;
    size_t fail_at;
    int lost_reply;
} Fixture;

static const uint16_t Opcodes[] = {
    0x203, 0x802, 0x301, 0x800, 0x816, 0x400, 0x400, 0x912,
    0x904, 0x908, 0x905, 0x909, 0x900, 0x930, 0x933, 0x936,
    0x92F, 0x938, 0x934, 0x931, 0x902, 0x90A, 0x906, 0x914, 0x401,
    0x401, 0x817, 0x801, 0x302, 0x803
};

static int Firmware(void *context, const uint8_t *input, size_t input_size,
                    uint8_t *output, size_t capacity, size_t *size)
{
    Fixture *fixture = context;
    size_t index = fixture->index++;
    uint64_t opcode = ConnectX4ReadBe(input, 2);

    assert(index < sizeof(Opcodes) / sizeof(Opcodes[0]));
    assert(opcode == Opcodes[index] && capacity == 16);
    if (index == fixture->fail_at) {
        if (fixture->lost_reply) {
            return -1;
        }
        output[0] = 4;
    }
    if (opcode == 0x203) {
        ConnectX4WriteBe(output + 12, 4, 0x12345678);
    }
    if (opcode == 0x904) {
        assert(input_size == 0x118 && input[0x20] == 0xB1);
        assert(ConnectX4ReadBe(input + 0x110, 8) == 0x4000);
    }
    if (opcode == 0x908) {
        assert(input_size == 0x118 && input[0x20] == 0x90);
        assert(ConnectX4ReadBe(input + 0x110, 8) == 0x5000);
    }
    if (opcode == 0x936) {
        assert(input_size == 0x348);
        assert(ConnectX4ReadBe(input + 0x340, 4) == (2u << 24 | 12));
    }
    ConnectX4WriteBe(output + 8, 4, index);
    *size = capacity;
    return 0;
}

static int PortFirmware(void *context, const uint8_t *input, size_t input_size,
                        uint8_t *output, size_t capacity, size_t *size)
{
    unsigned *step = context;
    unsigned command = (*step)++;

    switch (command) {
    case 0:
        assert(input_size == 16 && capacity == 0x110);
        assert(ConnectX4ReadBe(input, 2) == 0x754);
        output[0x10] = 1;
        ConnectX4WriteBe(output + 0x36, 2, 1500);
        ConnectX4WriteBe(output + 0x106, 6, UINT64_C(0x0C42A16094C1));
        break;
    case 1:
        assert(input_size == 0x20 && capacity == 0x20);
        assert(ConnectX4ReadBe(input, 2) == 0x805);
        assert(ConnectX4ReadBe(input + 10, 2) == 0x5006);
        assert(input[7] == 0 && input[17] == 1 && input[18] == 1 && input[20] == 0x80);
        break;
    case 2:
        assert(input_size == 0x20 && capacity == 0x20);
        assert(ConnectX4ReadBe(input + 10, 2) == 0x5006);
        assert(input[7] == 1 && input[17] == 1);
        output[19] = 1;
        break;
    case 3:
        assert(input_size == 0x50 && capacity == 0x50);
        assert(ConnectX4ReadBe(input + 10, 2) == 0x5004);
        assert(input[7] == 1 && input[17] == 1 && input[19] == 4);
        ConnectX4WriteBe(output + 0x34, 4, 0x00100000);
        break;
    default:
        assert(0);
    }
    *size = capacity;
    return 0;
}

int main(void)
{
    ConnectX4EthernetDma dma = {0x1000, 0x2000, 0x3000, 0x4000, 0x5000, 0x6000};
    ConnectX4EthernetObjects objects = {0};
    Fixture fixture = {0, (size_t)-1, 0};
    ConnectX4Hca hca = {Firmware, &fixture};
    unsigned port_steps = 0;
    ConnectX4Hca port_hca = {PortFirmware, &port_steps};
    ConnectX4EthernetPort port;
    ConnectX4EthernetLink link;

    TestRings();
    assert(ConnectX4ReadEthernetPort(&port_hca, &port) == ConnectX4HcaOk);
    assert(port.mac[0] == 0x0C && port.mac[5] == 0xC1 && port.mtu == 1500);
    assert(port.min_inline_mode == 1);
    assert(ConnectX4SetEthernetAdmin(&port_hca, 1) == ConnectX4HcaOk);
    assert(ConnectX4ReadEthernetLink(&port_hca, &link) == ConnectX4HcaOk);
    assert(link.up && link.bits_per_second == UINT64_C(100000000000));
    assert(port_steps == 4);
    assert(ConnectX4CreateEthernetObjects(&hca, &dma, &objects) == ConnectX4HcaOk);
    assert(objects.created == ConnectX4EthernetObjectCount && !objects.requires_reset);
    assert(objects.reserved_lkey == 0x12345678);
    assert(ConnectX4DestroyEthernetObjects(&hca, &objects) == ConnectX4HcaOk);
    assert(objects.created == 0 && fixture.index == sizeof(Opcodes) / sizeof(Opcodes[0]));
    fixture = (Fixture){0, 8, 1};
    assert(ConnectX4CreateEthernetObjects(&hca, &dma, &objects) ==
           ConnectX4HcaTransportError);
    assert(objects.created == 7 && objects.requires_reset);
    assert(ConnectX4DestroyEthernetObjects(&hca, &objects) == ConnectX4HcaInvalidArgument);
    return 0;
}
