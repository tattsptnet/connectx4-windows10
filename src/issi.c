#include "issi.h"

enum {
    QueryIssi = 0x010A,
    SetIssi = 0x010B,
    CommandSize = 16,
    StatusOffset = 0,
    SyndromeOffset = 4,
    CurrentVersionOffset = 10,
    SupportedVersionsOffset = 108,
    QueryReplySize = 112,
    SetReplySize = 16,
    ReplyHeaderSize = 8,
    FirmwareBadOpcode = 2,
    Version0Bit = 1u << 0,
    Version1Bit = 1u << 1
};

static uint32_t ReadBigEndian32(const uint8_t *bytes)
{
    return ((uint32_t)bytes[0] << 24) | ((uint32_t)bytes[1] << 16) |
           ((uint32_t)bytes[2] << 8) | (uint32_t)bytes[3];
}

static ConnectX4IssiStatus Execute(
    ConnectX4Command command, void *context, uint16_t opcode,
    uint8_t *output, size_t output_capacity, ConnectX4IssiResult *result)
{
    uint8_t input[CommandSize] = {0};
    size_t output_size = 0;

    input[0] = (uint8_t)(opcode >> 8);
    input[1] = (uint8_t)opcode;
    if (opcode == SetIssi) {
        input[CurrentVersionOffset + 1] = 1;
    }

    result->opcode = opcode;
    result->firmware_status = 0;
    result->firmware_syndrome = 0;
    if (command(context, input, sizeof(input), output, output_capacity,
                &output_size) != 0) {
        return ConnectX4IssiTransportFailure;
    }
    if (output_size < ReplyHeaderSize || output_size > output_capacity) {
        return ConnectX4IssiInvalidReply;
    }

    result->firmware_status = output[StatusOffset];
    result->firmware_syndrome = ReadBigEndian32(output + SyndromeOffset);
    if (result->firmware_status != 0) {
        return ConnectX4IssiFirmwareRejected;
    }
    if (output_size != output_capacity) {
        return ConnectX4IssiInvalidReply;
    }
    return ConnectX4IssiReady;
}

ConnectX4IssiStatus ConnectX4SelectIssiOne(
    ConnectX4Command command, void *context, ConnectX4IssiResult *result)
{
    uint8_t reply[SetReplySize] = {0};
    ConnectX4IssiStatus status;

    if (command == NULL || result == NULL) {
        return ConnectX4IssiInvalidArgument;
    }
    result->version = 0;
    status = Execute(command, context, SetIssi, reply, sizeof(reply), result);
    if (status == ConnectX4IssiReady) {
        result->version = 1;
    }
    return status;
}

ConnectX4IssiStatus ConnectX4NegotiateIssi(
    ConnectX4Command command, void *context, ConnectX4IssiResult *result)
{
    uint8_t query_reply[QueryReplySize] = {0};
    ConnectX4IssiStatus status;

    if (command == NULL || result == NULL) {
        return ConnectX4IssiInvalidArgument;
    }
    *result = (ConnectX4IssiResult){0};
    status = Execute(command, context, QueryIssi, query_reply,
                     sizeof(query_reply), result);
    if (status == ConnectX4IssiFirmwareRejected &&
        result->firmware_status == FirmwareBadOpcode) {
        return ConnectX4IssiReady;
    }
    if (status != ConnectX4IssiReady) {
        return status;
    }

    result->supported_versions = ReadBigEndian32(
        query_reply + SupportedVersionsOffset);
    if ((result->supported_versions & Version1Bit) != 0) {
        return ConnectX4SelectIssiOne(command, context, result);
    }
    if (query_reply[CurrentVersionOffset] == 0 &&
        query_reply[CurrentVersionOffset + 1] == 0 &&
        (result->supported_versions == 0 ||
         (result->supported_versions & Version0Bit) != 0)) {
        return ConnectX4IssiReady;
    }
    return ConnectX4IssiNoCommonVersion;
}
