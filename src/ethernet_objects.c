#include "ethernet_objects.h"

#include "connectx_bytes.h"

enum {
    ReplySize = 16,
    SendCqOpcode = 0x400,
    QueueContextSize = 0x118,
    QueueLogEntries = 6,
    NicReceiveTable = 0,
    FlowForward = 4,
    FlowDestinationTir = 2,
    IdMask = 0xFFFFFF,
    PageSize = 4096
};

static const uint16_t DestroyOpcode[ConnectX4EthernetObjectCount] = {
    0x803, 0x302, 0x801, 0x817, 0x401, 0x401, 0x914,
    0x906, 0x90A, 0x902, 0x931, 0x934, 0x938
};

static void Set32(uint8_t *input, size_t offset, uint32_t value)
{
    ConnectX4WriteBe(input + offset, 4, value);
}

static ConnectX4HcaStatus Command(ConnectX4Hca *hca, uint16_t opcode,
    uint8_t *input, size_t input_size, uint8_t *reply)
{
    return ConnectX4ExecuteHcaCommand(hca, opcode, input, input_size, reply, ReplySize);
}

static ConnectX4HcaStatus Create(ConnectX4Hca *hca,
    ConnectX4EthernetObjects *objects, uint16_t opcode,
    uint8_t *input, size_t size, uint32_t result_mask)
{
    uint8_t reply[ReplySize] = {0};
    ConnectX4HcaStatus status = Command(hca, opcode, input, size, reply);

    if (status == ConnectX4HcaOk) {
        objects->ids[objects->created++] =
            (uint32_t)ConnectX4ReadBe(reply + 8, 4) & result_mask;
    } else if (status != ConnectX4HcaFirmwareError) {
        objects->requires_reset = 1;
    }
    return status;
}

static ConnectX4HcaStatus CreateCq(ConnectX4Hca *hca,
    ConnectX4EthernetObjects *objects, uint64_t ring, uint64_t db)
{
    uint8_t input[QueueContextSize] = {0};

    Set32(input, 0x1C, QueueLogEntries << 24 | objects->ids[ConnectX4Uar]);
    Set32(input, 0x24, objects->ids[ConnectX4EventQueue]);
    ConnectX4WriteBe(input + 0x48, 8, db);
    ConnectX4WriteBe(input + 0x110, 8, ring);
    return Create(hca, objects, SendCqOpcode, input, sizeof(input), IdMask);
}

static ConnectX4HcaStatus SetQueueReady(ConnectX4Hca *hca, uint16_t opcode,
                                       uint32_t queue_id)
{
    uint8_t input[0x110] = {0};
    uint8_t reply[ReplySize] = {0};

    Set32(input, 8, queue_id);
    Set32(input, 0x20, 1u << 20);
    return Command(hca, opcode, input, sizeof(input), reply);
}

static int PageAligned(uint64_t address)
{
    return address != 0 && (address & (PageSize - 1)) == 0;
}

ConnectX4HcaStatus ConnectX4CreateEthernetObjects(ConnectX4Hca *hca,
    const ConnectX4EthernetDma *dma, ConnectX4EthernetObjects *objects)
{
    uint8_t input[0x348] = {0};
    uint8_t reply[ReplySize] = {0};
    ConnectX4HcaStatus status;
    const uint32_t page_event_mask = 1u << 11;
    const uint32_t port_event_mask = 1u << 9;
    const uint32_t cq_error_event_mask = 1u << 4;

    if (hca == NULL || hca->command == NULL || dma == NULL || objects == NULL ||
        objects->created != 0 || objects->requires_reset ||
        !PageAligned(dma->event_ring) || !PageAligned(dma->send_completion) ||
        !PageAligned(dma->receive_completion) || !PageAligned(dma->send_ring) ||
        !PageAligned(dma->receive_ring) || !PageAligned(dma->doorbells)) {
        return ConnectX4HcaInvalidArgument;
    }
    status = Command(hca, 0x203, input, 16, reply);
    if (status != ConnectX4HcaOk) {
        return status;
    }
    objects->reserved_lkey = (uint32_t)ConnectX4ReadBe(reply + 12, 4);

    status = Create(hca, objects, 0x802, input, 16, IdMask);
    if (status != ConnectX4HcaOk) {
        return status;
    }
    Set32(input, 0x1C, QueueLogEntries << 24 | objects->ids[ConnectX4Uar]);
    Set32(input, 0x5C, page_event_mask | port_event_mask | cq_error_event_mask);
    ConnectX4WriteBe(input + 0x110, 8, dma->event_ring);
    status = Create(hca, objects, 0x301, input, QueueContextSize, 0xFF);
    if (status != ConnectX4HcaOk) {
        return status;
    }
    status = Create(hca, objects, 0x800, (uint8_t[16]){0}, 16, IdMask);
    if (status != ConnectX4HcaOk) {
        return status;
    }
    status = Create(hca, objects, 0x816, (uint8_t[16]){0}, 16, IdMask);
    if (status != ConnectX4HcaOk) {
        return status;
    }
    status = CreateCq(hca, objects, dma->send_completion,
                      dma->doorbells + ConnectX4SendCqDoorbell);
    if (status != ConnectX4HcaOk) {
        return status;
    }
    status = CreateCq(hca, objects, dma->receive_completion,
                      dma->doorbells + ConnectX4ReceiveCqDoorbell);
    if (status != ConnectX4HcaOk) {
        return status;
    }
    for (size_t byte = 0; byte < sizeof(input); ++byte) {
        input[byte] = 0;
    }
    Set32(input, 0x44, objects->ids[ConnectX4TransportDomain]);
    status = Create(hca, objects, 0x912, input, 0xC0, IdMask);
    if (status != ConnectX4HcaOk) {
        return status;
    }
    Set32(input, 0x20, 0xB1000000u);
    Set32(input, 0x28, objects->ids[ConnectX4SendCompletion]);
    Set32(input, 0x40, 1u << 16);
    Set32(input, 0x44, 0);
    Set32(input, 0x4C, objects->ids[ConnectX4SendInterface]);
    Set32(input, 0x50, 1u << 28);
    Set32(input, 0x58, objects->ids[ConnectX4ProtectionDomain]);
    Set32(input, 0x5C, objects->ids[ConnectX4Uar]);
    ConnectX4WriteBe(input + 0x60, 8, dma->doorbells + ConnectX4WorkDoorbell);
    Set32(input, 0x70, 6u << 16 | QueueLogEntries);
    ConnectX4WriteBe(input + 0x110, 8, dma->send_ring);
    status = Create(hca, objects, 0x904, input, QueueContextSize, IdMask);
    if (status != ConnectX4HcaOk) {
        return status;
    }
    Set32(input, 0x20, 0x90000000u);
    Set32(input, 0x28, objects->ids[ConnectX4ReceiveCompletion]);
    Set32(input, 0x40, 0);
    Set32(input, 0x4C, 0);
    Set32(input, 0x5C, 0);
    Set32(input, 0x70, 4u << 16 | QueueLogEntries);
    ConnectX4WriteBe(input + 0x110, 8, dma->receive_ring);
    status = Create(hca, objects, 0x908, input, QueueContextSize, IdMask);
    if (status != ConnectX4HcaOk) {
        return status;
    }
    status = SetQueueReady(hca, 0x905, objects->ids[ConnectX4SendQueue]);
    if (status == ConnectX4HcaOk) {
        status = SetQueueReady(hca, 0x909, objects->ids[ConnectX4ReceiveQueue]);
    }
    if (status != ConnectX4HcaOk) {
        objects->requires_reset = status != ConnectX4HcaFirmwareError;
        return status;
    }
    for (size_t byte = 0; byte < sizeof(input); ++byte) {
        input[byte] = 0;
    }
    Set32(input, 0x3C, objects->ids[ConnectX4ReceiveQueue]);
    Set32(input, 0x44, objects->ids[ConnectX4TransportDomain]);
    status = Create(hca, objects, 0x900, input, 0x110, IdMask);
    if (status != ConnectX4HcaOk) {
        return status;
    }
    status = Create(hca, objects, 0x930, (uint8_t[64]){0}, 64, IdMask);
    if (status != ConnectX4HcaOk) {
        return status;
    }
    {
        uint8_t group[0x400] = {0};
        Set32(group, 0x14, objects->ids[ConnectX4IngressTable]);
        status = Create(hca, objects, 0x933, group, sizeof(group), IdMask);
    }
    if (status != ConnectX4HcaOk) {
        return status;
    }
    Set32(input, 0x10, NicReceiveTable << 24);
    Set32(input, 0x14, objects->ids[ConnectX4IngressTable]);
    Set32(input, 0x3C, 0);
    Set32(input, 0x44, objects->ids[ConnectX4IngressGroup]);
    Set32(input, 0x4C, FlowForward);
    Set32(input, 0x50, 1);
    Set32(input, 0x340, FlowDestinationTir << 24 | objects->ids[ConnectX4ReceiveInterface]);
    status = Create(hca, objects, 0x936, input, sizeof(input), 0);
    if (status != ConnectX4HcaOk) {
        return status;
    }
    {
        uint8_t root[64] = {0};
        Set32(root, 0x14, objects->ids[ConnectX4IngressTable]);
        status = Command(hca, 0x92F, root, sizeof(root), reply);
        if (status != ConnectX4HcaOk && status != ConnectX4HcaFirmwareError) {
            objects->requires_reset = 1;
        }
    }
    return status;
}

ConnectX4HcaStatus ConnectX4DestroyEthernetObjects(ConnectX4Hca *hca,
    ConnectX4EthernetObjects *objects)
{
    if (hca == NULL || hca->command == NULL || objects == NULL ||
        objects->created > ConnectX4EthernetObjectCount || objects->requires_reset) {
        return ConnectX4HcaInvalidArgument;
    }
    while (objects->created != 0) {
        uint8_t input[64] = {0};
        uint8_t reply[ReplySize] = {0};
        size_t index = objects->created - 1;
        size_t length = 16;
        ConnectX4HcaStatus status;

        if (index >= ConnectX4IngressTable) {
            Set32(input, 0x14, objects->ids[ConnectX4IngressTable]);
            if (index == ConnectX4IngressGroup) {
                Set32(input, 0x18, objects->ids[index]);
            }
            length = sizeof(input);
        } else {
            Set32(input, 8, objects->ids[index]);
        }
        status = Command(hca, DestroyOpcode[index], input, length, reply);
        if (status != ConnectX4HcaOk) {
            objects->requires_reset = 1;
            return status;
        }
        --objects->created;
    }
    return ConnectX4HcaOk;
}
