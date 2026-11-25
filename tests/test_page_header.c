#include "../include/fs_format.h"
#include "../include/flash.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#define CHECK(condition, message)                       \
    do                                                  \
    {                                                   \
        if (!(condition))                               \
        {                                               \
            fprintf(stderr, "FAIL: %s\n", message);      \
            return 1;                                   \
        }                                               \
    } while (0)

static int headers_equal(const PageHeader *a, const PageHeader *b)
{
    return a->magic == b->magic &&
           a->format_version == b->format_version &&
           a->record_kind == b->record_kind &&
           a->page_id == b->page_id &&
           a->data_slot == b->data_slot &&
           a->file_id == b->file_id &&
           a->file_version == b->file_version &&
           a->transaction_id == b->transaction_id &&
           a->file_page_index == b->file_page_index &&
           a->payload_length == b->payload_length &&
           a->payload_crc32 == b->payload_crc32 &&
           a->header_crc32 == b->header_crc32;
}

int main(void)
{
    /* Independent endian checks catch paired encoder/decoder mistakes. */
    unsigned char bytes[8];

    const unsigned char expected16[2] = {0xCD, 0xAB};
    fs_put_u16_le(bytes, UINT16_C(0xABCD));
    CHECK(memcmp(bytes, expected16, 2) == 0, "16-bit encoding");
    CHECK(fs_get_u16_le(expected16) == UINT16_C(0xABCD),
          "16-bit decoding");

    const unsigned char expected64[8] = {
        0xEF, 0xCD, 0xAB, 0x89, 0x67, 0x45, 0x23, 0x01
    };

    fs_put_u64_le(bytes, UINT64_C(0x0123456789ABCDEF));
    CHECK(memcmp(bytes, expected64, 8) == 0, "64-bit encoding");
    CHECK(fs_get_u64_le(expected64) == UINT64_C(0x0123456789ABCDEF),
          "64-bit decoding");

    const unsigned char crc_input[] = "123456789";
    CHECK(fs_crc32(crc_input, 9) == UINT32_C(0xCBF43926),
          "CRC known-answer check");
    CHECK(fs_crc32(crc_input, 0) == 0, "Empty CRC");

    const unsigned char payload[] = {'A', 'B', 'C'};

    PageHeader original = {
        .magic = PH_MAGIC,
        .format_version = FORMAT_VERSION,
        .record_kind = RECORD_KIND_FILE_DATA,
        .page_id = UINT64_C(0x0123456789ABCDEF),
        .data_slot = 32,
        .file_id = UINT64_C(0xFEDCBA9876543210),
        .file_version = UINT64_C(0x1122334455667788),
        .transaction_id = UINT64_C(0x8877665544332211),
        .file_page_index = 3,
        .payload_length = sizeof(payload),
        .payload_crc32 = fs_crc32(payload, sizeof(payload)),
        /* The encoder must ignore this supplied value. */
        .header_crc32 = 0
    };

    /* Guard bytes detect writes outside the 64-byte destination. */
    unsigned char guarded[PAGE_HEADER_ENCODED_SIZE + 2];
    memset(guarded, 0xA5, sizeof(guarded));
    unsigned char *encoded = guarded + 1;

    CHECK(fs_encode_page_header(&original, encoded) == 0,
          "Header encoding");
    CHECK(guarded[0] == 0xA5 &&
          guarded[sizeof(guarded) - 1] == 0xA5,
          "Encoder stays within 64 bytes");

    uint32_t calculated_crc = fs_crc32(encoded, 60);
    CHECK(fs_get_u32_le(encoded + 60) == calculated_crc,
          "Stored header CRC");

    PageHeader decoded;
    CHECK(fs_decode_page_header(encoded, &decoded) == 0,
          "Header decoding");

    PageHeader expected = original;
    expected.header_crc32 = calculated_crc;

    CHECK(headers_equal(&decoded, &expected), "All fields round-trip");
    CHECK(original.header_crc32 == 0, "Encoder leaves input unchanged");

    /* Flip one bit in every encoded byte, including the checksum. */
    unsigned char damaged[PAGE_HEADER_ENCODED_SIZE];

    for (size_t i = 0; i < PAGE_HEADER_ENCODED_SIZE; i++)
    {
        memcpy(damaged, encoded, sizeof(damaged));
        damaged[i] ^= 0x01;

        PageHeader output = expected;
        errno = 0;

        CHECK(fs_decode_page_header(damaged, &output) == -1 &&
              errno == EBADMSG,
              "Corrupted header rejected");
        CHECK(headers_equal(&output, &expected),
              "Rejected decode leaves output unchanged");
    }

    /*
     * Make structurally invalid headers with valid CRCs.
     * This checks field validation independently of CRC validation.
     */
    const size_t invalid_offsets[] = {0, 4, 6, 16, 52};
    const uint64_t invalid_values[] = {
        PH_MAGIC ^ 1U,
        FORMAT_VERSION + 1U,
        RECORD_KIND_FILE_DATA ^ 1U,
        FLASH_PAGE_COUNT,
        FLASH_PAGE_SIZE + 1U
    };

    for (size_t i = 0; i < 5; i++)
    {
        memcpy(damaged, encoded, sizeof(damaged));

        if (invalid_offsets[i] == 4 || invalid_offsets[i] == 6)
            fs_put_u16_le(damaged + invalid_offsets[i],
                          (uint16_t)invalid_values[i]);
        else if (invalid_offsets[i] == 16)
            fs_put_u64_le(damaged + invalid_offsets[i], invalid_values[i]);
        else
            fs_put_u32_le(damaged + invalid_offsets[i],
                          (uint32_t)invalid_values[i]);

        fs_put_u32_le(damaged + 60, fs_crc32(damaged, 60));

        PageHeader output = expected;
        errno = 0;

        CHECK(fs_decode_page_header(damaged, &output) == -1 &&
              errno == EINVAL,
              "Invalid field rejected despite valid CRC");
        CHECK(headers_equal(&output, &expected),
              "Invalid field leaves output unchanged");
    }

    /* Encoder validation checks. */
    for (size_t i = 0; i < 5; i++)
    {
        PageHeader invalid = original;

        switch (i)
        {
            case 0: invalid.magic ^= 1U; break;
            case 1: invalid.format_version++; break;
            case 2: invalid.record_kind ^= 1U; break;
            case 3: invalid.data_slot = FLASH_PAGE_COUNT; break;
            case 4: invalid.payload_length = FLASH_PAGE_SIZE + 1U; break;
        }

        errno = 0;
        CHECK(fs_encode_page_header(&invalid, damaged) == -1 &&
              errno == EINVAL, "Encoder rejects invalid field");
    }

    /* Accepted boundary values. */
    PageHeader boundary = original;
    boundary.data_slot = FLASH_PAGE_COUNT - 1;
    boundary.payload_length = FLASH_PAGE_SIZE;

    CHECK(fs_encode_page_header(&boundary, damaged) == 0 &&
          fs_decode_page_header(damaged, &decoded) == 0,
          "Last slot and full payload accepted");

    boundary.payload_length = 0;
    CHECK(fs_encode_page_header(&boundary, damaged) == 0 &&
          fs_decode_page_header(damaged, &decoded) == 0,
          "Zero payload length accepted");

    /* Null-pointer handling. */
    errno = 0;
    CHECK(fs_encode_page_header(NULL, damaged) == -1 &&
          errno == EINVAL, "Null encoder input");

    errno = 0;
    CHECK(fs_encode_page_header(&original, NULL) == -1 &&
          errno == EINVAL, "Null encoder destination");

    errno = 0;
    CHECK(fs_decode_page_header(NULL, &decoded) == -1 &&
          errno == EINVAL, "Null decoder source");

    errno = 0;
    CHECK(fs_decode_page_header(encoded, NULL) == -1 &&
          errno == EINVAL, "Null decoder output");

    /* Payload integrity is checked separately from the header. */
    CHECK(fs_decode_page_header(encoded, &decoded) == 0,
          "Original header still valid");
    CHECK(fs_crc32(payload, decoded.payload_length) ==
          decoded.payload_crc32, "Original payload matches checksum");

    unsigned char changed_payload[sizeof(payload)];
    memcpy(changed_payload, payload, sizeof(payload));
    changed_payload[0] ^= 0x01;

    CHECK(fs_crc32(changed_payload, decoded.payload_length) !=
          decoded.payload_crc32, "Changed payload detected");

    puts("PASS: endian helpers, CRC, header encoding/decoding,");
    puts("      validation, corruption detection and payload checks.");
    return 0;
}