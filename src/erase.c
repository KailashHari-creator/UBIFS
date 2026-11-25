#include "../include/flash.h"
#include <fcntl.h>
#include <stdio.h>
#include <unistd.h>

int main(int argc, char *argv[])
{
    if (argc != 2)
    {
        fprintf(stderr, "Usage: %s <image-file>\n", argv[0]);
        return 1;
    }

    int fd = open(argv[1], O_RDWR);
    if (fd == -1)
    {
        perror("Opening image");
        return 1;
    }

    const size_t block_number = 0;

    if (flash_erase_block(fd, block_number) == -1)
    {
        perror("Erasing block");
        close(fd);
        return 1;
    }

    if (fsync(fd) == -1)
    {
        perror("Syncing image");
        close(fd);
        return 1;
    }

    unsigned char buffer[FLASH_PAGE_SIZE];
    size_t first_page = block_number * FLASH_PAGES_PER_BLOCK;

    for (size_t i = 0; i < FLASH_PAGES_PER_BLOCK; i++)
    {
        size_t page_number = first_page + i;

        if (flash_read_page(fd, page_number, buffer) == -1)
        {
            perror("Reading erased page");
            close(fd);
            return 1;
        }

        for (size_t j = 0; j < FLASH_PAGE_SIZE; j++)
        {
            if (buffer[j] != 0xFF)
            {
                fprintf(stderr,
                        "Erase verification failed: page %zu, byte %zu\n",
                        page_number, j);
                close(fd);
                return 1;
            }
        }
    }

    if (close(fd) == -1)
    {
        perror("Closing image");
        return 1;
    }

    printf("Block %zu erased and verified successfully.\n", block_number);
    return 0;
}