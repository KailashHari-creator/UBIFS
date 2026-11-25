#include "../include/fs_format.h"
#include "../include/flash.h"

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

int main(int argc, char *argv[])
{
    if (argc != 2)
    {
        fprintf(stderr, "Usage: %s <fresh-image>\n", argv[0]);
        return 1;
    }

    Superblock original = {
        .magic = FS_MAGIC,
        .format_version = FORMAT_VERSION,
        .page_size = FLASH_PAGE_SIZE,
        .pages_per_block = FLASH_PAGES_PER_BLOCK,
        .block_count = FLASH_BLOCK_COUNT,
        .image_size = FLASH_IMAGE_SIZE
    };

    unsigned char encoded[FLASH_PAGE_SIZE];
    unsigned char readback[FLASH_PAGE_SIZE];

    /* Check byte order independently of the decoder. */
    unsigned char bytes[4];
    fs_put_u32_le(bytes, UINT32_C(0x12345678));

    const unsigned char expected[4] = {0x78, 0x56, 0x34, 0x12};

    if (memcmp(bytes, expected, sizeof(expected)) != 0 ||
        fs_get_u32_le(expected) != UINT32_C(0x12345678))
    {
        fprintf(stderr, "Little-endian helper test failed.\n");
        return 1;
    }

    if (fs_encode_superblock(&original, encoded) == -1)
    {
        perror("Encoding superblock");
        return 1;
    }

    for (size_t i = SUPERBLOCK_ENCODED_SIZE; i < FLASH_PAGE_SIZE; i++)
    {
        if (encoded[i] != 0xFF)
        {
            fprintf(stderr, "Incorrect padding at byte %zu.\n", i);
            return 1;
        }
    }

    int fd = open(argv[1], O_RDWR);
    if (fd == -1)
    {
        perror("Opening image");
        return 1;
    }

    int status = 1;

    if (flash_program_page(fd, 0, encoded) == -1)
    {
        perror("Programming superblock");
        goto cleanup;
    }

    if (fsync(fd) == -1)
    {
        perror("Syncing image");
        goto cleanup;
    }

    if (flash_read_page(fd, 0, readback) == -1)
    {
        perror("Reading superblock");
        goto cleanup;
    }

    if (memcmp(encoded, readback, FLASH_PAGE_SIZE) != 0)
    {
        fprintf(stderr, "Stored page differs from encoded page.\n");
        goto cleanup;
    }

    Superblock decoded;

    if (fs_decode_superblock(readback, &decoded) == -1)
    {
        perror("Decoding superblock");
        goto cleanup;
    }

    if (decoded.magic != original.magic ||
        decoded.format_version != original.format_version ||
        decoded.page_size != original.page_size ||
        decoded.pages_per_block != original.pages_per_block ||
        decoded.block_count != original.block_count ||
        decoded.image_size != original.image_size)
    {
        fprintf(stderr, "Decoded fields do not match.\n");
        goto cleanup;
    }

    printf("Magic:           0x%08" PRIx32 "\n", decoded.magic);
    printf("Format version:  %" PRIu32 "\n", decoded.format_version);
    printf("Page size:       %" PRIu32 "\n", decoded.page_size);
    printf("Pages per block: %" PRIu32 "\n", decoded.pages_per_block);
    printf("Block count:     %" PRIu32 "\n", decoded.block_count);
    printf("Image size:      %" PRIu32 "\n", decoded.image_size);

    /* Corrupt only the RAM copy; the image remains unchanged. */
    readback[0] ^= 0x01;
    Superblock rejected = original;
    errno = 0;

    if (fs_decode_superblock(readback, &rejected) != -1 ||
        errno != EINVAL)
    {
        fprintf(stderr, "Corrupted magic was not correctly rejected.\n");
        goto cleanup;
    }

    if (rejected.magic != original.magic ||
        rejected.format_version != original.format_version ||
        rejected.page_size != original.page_size ||
        rejected.pages_per_block != original.pages_per_block ||
        rejected.block_count != original.block_count ||
        rejected.image_size != original.image_size)
    {
        fprintf(stderr, "Failed decoding modified the output structure.\n");
        goto cleanup;
    }

    status = 0;

cleanup:
    if (close(fd) == -1)
    {
        perror("Closing image");
        status = 1;
    }

    if (status == 0)
        printf("All superblock checks passed.\n");

    return status;
}