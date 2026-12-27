#include "command_queue.h"
#include "dma_address.h"
#include <assert.h>
#include <string.h>

int main(void)
{
    uint8_t descriptor[64] = {0};
    uint8_t input_area[ConnectX4MailboxBytes] = {0};
    uint8_t output_area[ConnectX4MailboxBytes] = {0};
    uint8_t input[ConnectX4CommandLimit] = {0x01, 0x0A};
    uint8_t output[ConnectX4CommandLimit] = {0};
    const uint64_t input_dma = UINT64_C(0x123456780000);
    const uint64_t output_dma = UINT64_C(0x123456790000);
    ConnectX4CommandMemory memory = {
        descriptor, input_area, output_area, input_dma, output_dma, 1
    };
    uint8_t delivery = 0;
    uint8_t signature = 0;

    assert(ConnectX4DmaRangeFits(0x1000, 4096));
    assert(ConnectX4DmaRangeFits(UINT64_C(0xFFFFF000), 4096));
    assert(!ConnectX4DmaRangeFits(UINT64_C(0xFFFFF000), 4097));
    assert(!ConnectX4DmaRangeFits(UINT64_C(0x100000000), 4096));
    assert(!ConnectX4DmaRangeFits(0, 4096));
    assert(!ConnectX4DmaRangeFits(0x1000, 0));

    assert(ConnectX4CheckGeometry(0x56) == ConnectX4QueueOk);
    assert(ConnectX4CheckGeometry(0x57) == ConnectX4QueueOk);
    assert(ConnectX4CheckGeometry(0x58) == ConnectX4QueueUnsupportedGeometry);
    assert(ConnectX4CheckGeometry(0x55) == ConnectX4QueueUnsupportedGeometry);
    assert(ConnectX4CheckGeometry(0x66) == ConnectX4QueueUnsupportedGeometry);
    assert(ConnectX4ValidateCommandWindow(0, 0x56, 1) == ConnectX4QueueOk);
    assert(ConnectX4ValidateCommandWindow(0, 0x156, 1) == ConnectX4QueueOk);
    assert(ConnectX4ValidateCommandWindow(0, 0x1056, 1) == ConnectX4QueueExistingAddress);
    assert(ConnectX4ValidateCommandWindow(0, 0x60C73156, 1) == ConnectX4QueueOk);
    assert(ConnectX4ValidateCommandWindow(0, 0x60C73256, 1) == ConnectX4QueueExistingAddress);
    assert(ConnectX4ValidateCommandWindow(0, 0x60C73556, 1) == ConnectX4QueueExistingAddress);
    assert(ConnectX4ValidateCommandWindow(1, 0x56, 1) == ConnectX4QueueExistingAddress);
    assert(ConnectX4ValidateCommandWindow(1, 0x1056, 0) == ConnectX4QueueOk);
    assert(ConnectX4ValidateCommandWindow(UINT32_MAX, 0x56, 0) == ConnectX4QueueDeliveryError);
    assert(ConnectX4ValidateCommandWindow(0, UINT32_MAX, 1) == ConnectX4QueueDeliveryError);
    assert(ConnectX4ValidateCommandWindow(0, 0x55, 1) == ConnectX4QueueUnsupportedGeometry);
    assert(ConnectX4VerifyCommandAddress(1, 0x2056, UINT64_C(0x100002000)) == ConnectX4QueueOk);
    assert(ConnectX4VerifyCommandAddress(1, 0x3056, UINT64_C(0x100002000)) == ConnectX4QueueAddressMismatch);
    assert(ConnectX4VerifyCommandAddress(0, UINT32_MAX, UINT64_C(0x100002000)) == ConnectX4QueueDeliveryError);

    assert(ConnectX4PrepareCommand(&memory, 0, input, 16, 112) ==
           ConnectX4QueueBadArgument);
    assert(ConnectX4PrepareCommand(&memory, 1, input, 16, sizeof(output) + 1) ==
           ConnectX4QueueBadArgument);
    assert(ConnectX4PrepareCommand(&memory, 1, input, 16, 112) ==
           ConnectX4QueueOk);
    assert(descriptor[0] == 7 && descriptor[7] == 16);
    assert(descriptor[16] == 1 && descriptor[17] == 0x0A);
    assert(descriptor[49] == 0 && descriptor[50] == 0x12);
    assert(descriptor[53] == 0x79 && descriptor[59] == 112);
    assert(descriptor[60] == 1 && descriptor[63] == 1 && output_area[573] == 1);
    assert(output_area[574] == 0xFE && output_area[575] == 0);
    for (size_t byte = 0; byte < sizeof(descriptor); ++byte) {
        signature ^= descriptor[byte];
    }
    assert(signature == 0xFF);
    assert(ConnectX4PrepareCommand(&memory, 2, input, 16, 112) ==
           ConnectX4QueueBusy);
    assert(ConnectX4ReadCommand(&memory, 1, output, 112, &delivery) ==
           ConnectX4QueueBusy);
    descriptor[63] = 4;
    assert(ConnectX4ReadCommand(&memory, 1, output, 112, &delivery) ==
           ConnectX4QueueDeliveryError && delivery == 2);
    descriptor[63] = 0;
    assert(ConnectX4ReadCommand(&memory, 2, output, 112, &delivery) ==
           ConnectX4QueueTokenMismatch);
    descriptor[32] = 2;
    output_area[95] = 0xA5;
    assert(ConnectX4ReadCommand(&memory, 1, output, 112, &delivery) ==
           ConnectX4QueueOk);
    assert(output[0] == 2 && output[111] == 0xA5 && delivery == 0);

    memset(input + 16, 0xA5, sizeof(input) - 16);
    input[528] = 0x5A;
    assert(ConnectX4PrepareCommand(&memory, 255, input, sizeof(input),
                                  sizeof(output)) == ConnectX4QueueOk);
    assert(descriptor[6] == 16 && descriptor[7] == 16);
    assert(input_area[0] == 0xA5 && input_area[511] == 0xA5);
    assert(input_area[565] == 0x78 && input_area[566] == 0x04);
    assert(input_area[1024] == 0x5A && input_area[1024 + 571] == 1);
    assert(input_area[7 * 1024 + 569] == 0);
    assert(input_area[7 * 1024 + 571] == 7);
    assert(input_area[7 * 1024 + 573] == 255);
    assert(input_area[7 * 1024 + 565] == 0);
    for (size_t block = 0; block < ConnectX4MailboxCount; ++block) {
        const uint8_t *mailbox = input_area + block * ConnectX4MailboxStride;
        uint8_t control = 0;
        uint8_t full = 0;
        for (size_t offset = 0; offset < 576; ++offset) {
            full ^= mailbox[offset];
            if (offset >= 512 && offset < 575) {
                control ^= mailbox[offset];
            }
        }
        assert(control == 0xFF && full == 0xFF);
    }
    descriptor[63] = 0;
    output_area[7 * 1024 + 511] = 0x23;
    assert(ConnectX4ReadCommand(&memory, 255, output, sizeof(output), &delivery) ==
           ConnectX4QueueOk);
    assert(output[sizeof(output) - 1] == 0x23);

    memory.mailbox_checksums = 0;
    assert(ConnectX4PrepareCommand(&memory, 12, input, 24, 112) == ConnectX4QueueOk);
    assert(input_area[573] == 12 && input_area[574] == 0 && input_area[575] == 0);
    assert(output_area[573] == 12 && output_area[574] == 0 && output_area[575] == 0);
    descriptor[63] = 0;

    ++memory.input_dma;
    assert(ConnectX4PrepareCommand(&memory, 3, input, 17, 16) ==
           ConnectX4QueueBadArgument);
    memory.input_dma = UINT64_MAX - 511;
    assert(ConnectX4PrepareCommand(&memory, 3, input, 17, 16) ==
           ConnectX4QueueBadArgument);
    return 0;
}
