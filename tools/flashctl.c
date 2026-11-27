#define _POSIX_C_SOURCE 200809L
#include "../include/ubi.h"
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <unistd.h>
static int number(const char *text, uint64_t *value)
{
    char *end;
    errno = 0;
    uint64_t parsed = (uint64_t)strtoull(text, &end, 0);
    if (errno != 0 || end == text || *end != '\0' || text[0] == '-') {
        errno = EINVAL;
        return -1;
    }
    *value = parsed;
    return 0;
}
int main(int argc, char **argv)
{
    int valid = argc == 3 && strcmp(argv[2], "info") == 0;
    valid = valid || (argc == 4 &&
             (strcmp(argv[2], "bad") == 0 || strcmp(argv[2], "scrub") == 0 ||
              strcmp(argv[2], "erase") == 0));
    valid = valid || (argc == 7 && strcmp(argv[2], "flip") == 0);
    if (!valid) {
        fprintf(stderr, "Usage: %s <image> info\n"
                        "       %s <image> bad <physical-block>\n"
                        "       %s <image> scrub <logical-block>\n"
                        "       %s <image> erase <logical-block>\n"
                        "       %s <image> flip <physical-block> <page> <byte> <bit>\n",
                argv[0], argv[0], argv[0], argv[0], argv[0]);
        return 1;
    }
    int editing = argc != 3;
    int fd = open(argv[1], (editing ? O_RDWR : O_RDONLY) | O_CLOEXEC);
    if (fd == -1) {
        perror("Opening image");
        return 1;
    }
    int result = -1;
    if (flock(fd, (editing ? LOCK_EX : LOCK_SH) | LOCK_NB) == -1) {
        perror("Unmount the image before hardware inspection");
        close(fd);
        return 1;
    }
    if (ubi_detect(fd) != 1) {
        fprintf(stderr, "This command requires a UBI-simulated image.\n");
        close(fd);
        return 1;
    }
    uint64_t values[4] = {0};
    for (int i = 3; i < argc; i++)
        if (number(argv[i], &values[i - 3]) == -1)
            goto done;
    if (strcmp(argv[2], "info") == 0) {
        UbiInfo info;
        if (ubi_get_info(fd, &info) == -1)
            goto done;
        printf("Logical bytes: %u; physical bytes: %u; generation: %" PRIu64 "\n",
               FLASH_IMAGE_SIZE, UBI_RAW_IMAGE_SIZE, info.generation);
        printf("Bad-block mask: 0x%08" PRIx32 "\n", info.bad_mask);
        uint32_t used = info.bad_mask | 3U;
        for (size_t i = 0; i < FLASH_BLOCK_COUNT; i++) {
            used |= UINT32_C(1) << info.mapping[i];
            printf("LEB %zu -> PEB %" PRIu32 "\n", i, info.mapping[i]);
        }
        size_t spares = 0;
        for (size_t peb = 0; peb < UBI_PEB_COUNT; peb++) {
            const char *state = peb < UBI_META_BLOCKS ? "metadata" :
                (info.bad_mask & (UINT32_C(1) << peb)) ? "bad" :
                (used & (UINT32_C(1) << peb)) ? "mapped" : "spare";
            if (strcmp(state, "spare") == 0)
                spares++;
            printf("PEB %zu: %s, erases=%" PRIu64 "\n",
                   peb, state, info.erase_count[peb]);
        }
        printf("Usable spares: %zu\n", spares);
        result = 0;
    } else if (strcmp(argv[2], "bad") == 0)
        result = ubi_mark_bad(fd, (size_t)values[0]);
    else if (strcmp(argv[2], "scrub") == 0)
        result = ubi_scrub(fd, (size_t)values[0]);
    else if (strcmp(argv[2], "erase") == 0)
        result = flash_erase_block(fd, (size_t)values[0]);
    else if (values[3] <= UINT_MAX)
        result = ubi_flip_bit(fd, (size_t)values[0], (size_t)values[1],
                               (size_t)values[2], (unsigned int)values[3]);
    else
        errno = EINVAL;
done:
    if (result == -1)
        perror("Hardware command");
    if (close(fd) == -1)
        return 1;
    return result == 0 ? 0 : 1;
}
