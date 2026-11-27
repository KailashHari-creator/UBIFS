#define _POSIX_C_SOURCE 200809L
#include "../include/fs_core.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
int main(int argc, char **argv)
{
    if (argc != 2) {
        fprintf(stderr, "Usage: %s <new-image>\n", argv[0]);
        return 1;
    }
    time_t now = time(NULL);
    if (now == (time_t)-1) {
        perror("Reading time");
        return 1;
    }
    int fd = open(argv[1], O_RDWR | O_CREAT | O_EXCL, 0600);
    if (fd == -1) {
        perror("Creating image");
        return 1;
    }
    unsigned char page[FLASH_PAGE_SIZE];
    memset(page, 0xFF, sizeof(page));
    for (size_t i = 0; i < FLASH_PAGE_COUNT; i++) {
        size_t progress = 0;
        while (progress < sizeof(page)) {
            ssize_t result = write(fd, page + progress, sizeof(page) - progress);
            if (result > 0)
                progress += (size_t)result;
            else if (result == -1 && errno == EINTR)
                continue;
            else {
                if (result == 0)
                    errno = EIO;
                goto failure;
            }
        }
    }
    Superblock sb = {
        .magic = FS_MAGIC,
        .format_version = FORMAT_VERSION,
        .page_size = FLASH_PAGE_SIZE,
        .pages_per_block = FLASH_PAGES_PER_BLOCK,
        .block_count = FLASH_BLOCK_COUNT,
        .image_size = FLASH_IMAGE_SIZE
    };
    if (fs_encode_superblock(&sb, page) == -1 ||
        flash_program_page(fd, 0, page) == -1)
        goto failure;
    FsContext fs;
    if (fs_context_init_fresh(fd, &fs, (uint32_t)getuid(),
                              (uint32_t)getgid(), (uint64_t)now) == -1)
        goto failure;
    if (close(fd) == -1) {
        perror("Closing image");
        return 1;
    }
    printf("Created %s: %u bytes, format %u\n",
           argv[1], (unsigned int)FLASH_IMAGE_SIZE,
           (unsigned int)FORMAT_VERSION);
    return 0;
failure:
    perror("Formatting image");
    close(fd);
    unlink(argv[1]);
    return 1;
}