#include "ethernet_port.h"
#include "connectx_bytes.h"

enum {
    QueryVport = 0x754,
    AccessRegister = 0x805,
    PortTypeSpeed = 0x5004,
    PortAdminStatus = 0x5006,
    PortTypeSpeedBytes = 0x50,
    PortAdminStatusBytes = 0x20,
    RegisterIdOffset = 10,
    RegisterDataOffset = 16,
    LocalPortOffset = 17
};

static void SetRegisterHeader(uint8_t *input, uint16_t id, int read)
{
    input[7] = read != 0;
    ConnectX4WriteBe(input + RegisterIdOffset, 2, id);
    input[LocalPortOffset] = 1;
}

ConnectX4HcaStatus ConnectX4ReadEthernetPort(ConnectX4Hca *hca,
                                             ConnectX4EthernetPort *port)
{
    uint8_t input[16] = {0};
    uint8_t reply[0x110] = {0};
    uint8_t nonzero = 0;
    ConnectX4HcaStatus status;

    if (port == NULL) {
        return ConnectX4HcaInvalidArgument;
    }
    status = ConnectX4ExecuteHcaCommand(hca, QueryVport, input, sizeof(input),
                                       reply, sizeof(reply));
    if (status != ConnectX4HcaOk) {
        return status;
    }
    for (size_t byte = 0; byte < sizeof(port->mac); ++byte) {
        port->mac[byte] = reply[0x106 + byte];
        nonzero |= port->mac[byte];
    }
    if (nonzero == 0 || (port->mac[0] & 1) != 0) {
        return ConnectX4HcaInvalidReply;
    }
    port->min_inline_mode = reply[0x10] & 7;
    port->mtu = (uint16_t)ConnectX4ReadBe(reply + 0x36, 2);
    return ConnectX4HcaOk;
}

ConnectX4HcaStatus ConnectX4SetEthernetAdmin(ConnectX4Hca *hca, int up)
{
    uint8_t input[PortAdminStatusBytes] = {0};
    uint8_t reply[PortAdminStatusBytes] = {0};

    SetRegisterHeader(input, PortAdminStatus, 0);
    input[RegisterDataOffset + 2] = up ? 1 : 2;
    input[RegisterDataOffset + 4] = 0x80;
    return ConnectX4ExecuteHcaCommand(hca, AccessRegister, input, sizeof(input),
                                     reply, sizeof(reply));
}

static uint64_t LinkSpeed(uint32_t mode)
{
    static const struct {
        uint32_t mask;
        uint16_t gigabits;
    } modes[] = {
        {0x00000002, 1},
        {0x0000701C, 10},
        {0x38000000, 25},
        {0x000180C0, 40},
        {0xC0040000, 50},
        {0x00F00000, 100}
    };

    for (size_t index = 0; index < sizeof(modes) / sizeof(modes[0]); ++index) {
        if ((mode & modes[index].mask) != 0 && (mode & ~modes[index].mask) == 0) {
            return (uint64_t)modes[index].gigabits * UINT64_C(1000000000);
        }
    }
    return 0;
}

ConnectX4HcaStatus ConnectX4ReadEthernetLink(ConnectX4Hca *hca,
                                             ConnectX4EthernetLink *link)
{
    uint8_t port_input[PortAdminStatusBytes] = {0};
    uint8_t port_reply[PortAdminStatusBytes] = {0};
    uint8_t speed_input[PortTypeSpeedBytes] = {0};
    uint8_t speed_reply[PortTypeSpeedBytes] = {0};
    ConnectX4HcaStatus status;

    if (link == NULL) {
        return ConnectX4HcaInvalidArgument;
    }
    *link = (ConnectX4EthernetLink){0};
    SetRegisterHeader(port_input, PortAdminStatus, 1);
    status = ConnectX4ExecuteHcaCommand(hca, AccessRegister, port_input,
                                      sizeof(port_input), port_reply, sizeof(port_reply));
    if (status != ConnectX4HcaOk || (port_reply[19] & 0xF) != 1) {
        return status;
    }
    link->up = 1;
    SetRegisterHeader(speed_input, PortTypeSpeed, 1);
    speed_input[19] = 4;
    status = ConnectX4ExecuteHcaCommand(hca, AccessRegister, speed_input,
        sizeof(speed_input), speed_reply, sizeof(speed_reply));
    if (status == ConnectX4HcaOk) {
        link->bits_per_second = LinkSpeed((uint32_t)ConnectX4ReadBe(speed_reply + 0x34, 4));
    }
    return status;
}
