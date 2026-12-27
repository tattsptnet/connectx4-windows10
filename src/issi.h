#ifndef CONNECTX4_ISSI_H
#define CONNECTX4_ISSI_H

#include <stddef.h>
#include <stdint.h>

typedef enum ConnectX4IssiStatus {
    ConnectX4IssiReady,
    ConnectX4IssiInvalidArgument,
    ConnectX4IssiTransportFailure,
    ConnectX4IssiInvalidReply,
    ConnectX4IssiFirmwareRejected,
    ConnectX4IssiNoCommonVersion
} ConnectX4IssiStatus;

typedef struct ConnectX4IssiResult {
    uint16_t opcode;
    uint8_t firmware_status;
    uint32_t firmware_syndrome;
    uint32_t supported_versions;
    uint16_t version;
} ConnectX4IssiResult;

/*
 * Return zero only after a command completed with a valid firmware reply.
 * Report delivery failures and timeouts with a nonzero return value.
 * The transport must finish using both buffers before returning.
 */
typedef int (*ConnectX4Command)(
    void *context,
    const uint8_t *input,
    size_t input_size,
    uint8_t *output,
    size_t output_capacity,
    size_t *output_size);

/* Call during serialized initialization of a single PCI function. */
ConnectX4IssiStatus ConnectX4NegotiateIssi(
    ConnectX4Command command, void *context, ConnectX4IssiResult *result);
ConnectX4IssiStatus ConnectX4SelectIssiOne(
    ConnectX4Command command, void *context, ConnectX4IssiResult *result);

#endif
