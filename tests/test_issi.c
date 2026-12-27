#include "issi.h"
#include <assert.h>
#include <string.h>

typedef struct Reply {
    uint8_t firmware_status;
    uint32_t mask;
    size_t received;
    int transport_status;
    uint8_t current_version;
} Reply;

typedef struct Scenario {
    Reply query;
    Reply set;
    unsigned calls;
} Scenario;

static int Firmware(void *context, const uint8_t *input, size_t input_size,
                    uint8_t *output, size_t capacity, size_t *received)
{
    Scenario *scenario = context;
    Reply reply;
    uint8_t expected[16] = {0x01, 0x0A};

    assert(input_size == sizeof(expected));
    if (scenario->calls++ == 0) {
        assert(capacity == 112);
        reply = scenario->query;
        output[11] = reply.current_version;
        output[108] = (uint8_t)(reply.mask >> 24);
        output[109] = (uint8_t)(reply.mask >> 16);
        output[110] = (uint8_t)(reply.mask >> 8);
        output[111] = (uint8_t)reply.mask;
    } else {
        assert(scenario->calls == 2 && capacity == 16);
        reply = scenario->set;
        expected[1] = 0x0B;
        expected[11] = 1;
    }

    assert(memcmp(expected, input, input_size) == 0);
    output[0] = reply.firmware_status;
    output[4] = 0x12;
    output[5] = 0x34;
    output[6] = 0x56;
    output[7] = 0x78;
    *received = reply.received;
    return reply.transport_status;
}

int main(void)
{
    static const struct {
        Scenario scenario;
        ConnectX4IssiStatus status;
        unsigned calls;
        unsigned version;
        uint8_t firmware_status;
    } cases[] = {
        {{{0, 3, 112}, {0, 0, 16}}, ConnectX4IssiReady, 2, 1, 0},
        {{{0, 1, 112}}, ConnectX4IssiReady, 1, 0, 0},
        {{{0, 0, 112}}, ConnectX4IssiReady, 1, 0, 0},
        {{{2, 0, 8}}, ConnectX4IssiReady, 1, 0, 2},
        {{{2, 0, 8, -1}}, ConnectX4IssiTransportFailure, 1, 0, 0},
        {{{2, 0, 7}}, ConnectX4IssiInvalidReply, 1, 0, 0},
        {{{0, 2, 111}}, ConnectX4IssiInvalidReply, 1, 0, 0},
        {{{0, 2, 113}}, ConnectX4IssiInvalidReply, 1, 0, 0},
        {{{4, 0, 112}}, ConnectX4IssiFirmwareRejected, 1, 0, 4},
        {{{0, 0x04000000, 112}}, ConnectX4IssiNoCommonVersion, 1, 0, 0},
        {{{0, 1, 112, 0, 1}}, ConnectX4IssiNoCommonVersion, 1, 0, 0},
        {{{0, 2, 112}, {2, 0, 16}}, ConnectX4IssiFirmwareRejected, 2, 0, 2},
        {{{0, 2, 112}, {0, 0, 15}}, ConnectX4IssiInvalidReply, 2, 0, 0},
        {{{0, 2, 112}, {0, 0, 16, -1}}, ConnectX4IssiTransportFailure, 2, 0, 0}
    };
    size_t index;
    ConnectX4IssiResult result;
    Scenario direct = {{0}, {0, 0, 16}, 1};

    assert(ConnectX4NegotiateIssi(NULL, NULL, &result) ==
           ConnectX4IssiInvalidArgument);
    for (index = 0; index < sizeof(cases) / sizeof(cases[0]); ++index) {
        Scenario scenario = cases[index].scenario;
        assert(ConnectX4NegotiateIssi(Firmware, &scenario, &result) ==
               cases[index].status);
        assert(scenario.calls == cases[index].calls);
        assert(result.opcode == (scenario.calls == 2 ? 0x10B : 0x10A));
        assert(result.version == cases[index].version);
        assert(result.firmware_status == cases[index].firmware_status);
        if (result.firmware_status != 0) {
            assert(result.firmware_syndrome == 0x12345678);
        }
    }
    assert(ConnectX4SelectIssiOne(Firmware, &direct, &result) == ConnectX4IssiReady);
    assert(result.opcode == 0x10B && result.version == 1 && direct.calls == 2);
    direct.calls = 1;
    direct.set.firmware_status = 4;
    assert(ConnectX4SelectIssiOne(Firmware, &direct, &result) ==
           ConnectX4IssiFirmwareRejected);
    assert(result.version == 0 && result.firmware_status == 4);
    return 0;
}
