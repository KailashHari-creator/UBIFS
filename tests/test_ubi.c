#define _POSIX_C_SOURCE 200809L
#include "../include/fs_core.h"
#include "../include/fs_store.h"
#include "../include/ubi.h"
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL line %d: %s errno=%d\n", __LINE__, #x, errno); exit(1); } } while (0)
int main(int argc, char **argv)
{
    CHECK(argc == 2);
    int fd = open(argv[1], O_RDWR);
    CHECK(fd >= 0);
    FsContext fs;
    CHECK(fs_mount(fd, &fs) == 0);
    UbiInfo info;
    CHECK(ubi_get_info(fd, &info) == 0);
    CHECK(info.generation == 1);
    uint64_t id;
    CHECK(fs_create_file(&fs, 1, "data.bin", 8, 0644, 1000, 1000, 1, &id) == 0);
    unsigned char data[FS_PAYLOAD_SIZE * 5], back[sizeof(data)];
    for (size_t i = 0; i < sizeof(data); i++)
        data[i] = (unsigned char)(i % 251);
    size_t count, index;
    CHECK(fs_write_file(&fs, id, 0, data, sizeof(data), 2, &count) == 0);
    CHECK(fs_snapshot_create(&fs, "original", 3) == 0);
    CHECK(fs_read_file(&fs, id, 0, back, sizeof(back), &count) == 0);
    CHECK(count == sizeof(data) && memcmp(data, back, count) == 0);
    CHECK(fs_find_data_entry(&fs, id, 2, 0, &index) == 0);
    size_t logical_page = fs.data_entries[index].header_slot;
    size_t leb = logical_page / FLASH_PAGES_PER_BLOCK;
    size_t within = logical_page % FLASH_PAGES_PER_BLOCK;
    size_t peb = info.mapping[leb];
    UbiStats before, after;
    ubi_get_stats(&before);
    CHECK(ubi_flip_bit(fd, peb, within, PAGE_HEADER_ENCODED_SIZE, 0) == 0);
    CHECK(fs_read_file(&fs, id, 0, back, sizeof(back), &count) == 0);
    CHECK(count == sizeof(data) && memcmp(data, back, count) == 0);
    ubi_get_stats(&after);
    CHECK(after.corrected_chunks > before.corrected_chunks);
    CHECK(ubi_flip_bit(fd, peb, within, PAGE_HEADER_ENCODED_SIZE, 1) == 0);
    CHECK(fs_read_file(&fs, id, 0, back, sizeof(back), &count) == -1);
    CHECK(errno == EBADMSG);
    CHECK(fs_mount(fd, &fs) == -1);
    CHECK(ubi_flip_bit(fd, peb, within, PAGE_HEADER_ENCODED_SIZE, 0) == 0);
    CHECK(ubi_flip_bit(fd, peb, within, PAGE_HEADER_ENCODED_SIZE, 1) == 0);
    CHECK(fs_mount(fd, &fs) == 0);
    CHECK(ubi_scrub(fd, leb) == 0);
    CHECK(ubi_get_info(fd, &info) == 0);
    CHECK(info.mapping[leb] != peb);
    CHECK(fs_read_file(&fs, id, 0, back, sizeof(back), &count) == 0);
    CHECK(count == sizeof(data) && memcmp(data, back, count) == 0);
    peb = info.mapping[leb];
    CHECK(ubi_mark_bad(fd, peb) == 0);
    CHECK(ubi_get_info(fd, &info) == 0);
    CHECK(info.mapping[leb] != peb && (info.bad_mask & (UINT32_C(1) << peb)));
    CHECK(fs_mount(fd, &fs) == 0);
    CHECK(fs_read_file(&fs, id, 0, back, sizeof(back), &count) == 0);
    CHECK(count == sizeof(data) && memcmp(data, back, count) == 0);
    for (size_t i = 0; i < 60; i++)
        CHECK(flash_erase_block(fd, FLASH_BLOCK_COUNT - 1) == 0);
    CHECK(fs_mount(fd, &fs) == 0);
    CHECK(fs_read_file(&fs, id, 0, back, sizeof(back), &count) == 0);
    CHECK(count == sizeof(data) && memcmp(data, back, count) == 0);
    CHECK(ubi_get_info(fd, &info) == 0);
    uint64_t minimum = UINT64_MAX, maximum = 0;
    for (size_t i = UBI_META_BLOCKS; i < UBI_PEB_COUNT; i++) {
        if (info.bad_mask & (UINT32_C(1) << i))
            continue;
        if (info.erase_count[i] < minimum)
            minimum = info.erase_count[i];
        if (info.erase_count[i] > maximum)
            maximum = info.erase_count[i];
    }
    CHECK(maximum - minimum <= 6);
    FsContext view;
    CHECK(fs_open_snapshot(fd, "original", &view) == 0);
    CHECK(fs_read_file(&view, id, 0, back, sizeof(back), &count) == 0);
    CHECK(count == sizeof(data) && memcmp(data, back, count) == 0);
    unsigned char erased[FLASH_PAGE_SIZE];
    memset(erased, 0xFF, sizeof(erased));
    size_t reserved_page = (FLASH_BLOCK_COUNT - 1) * FLASH_PAGES_PER_BLOCK;
    CHECK(flash_program_page(fd, reserved_page, erased) == 0);
    CHECK(flash_program_page(fd, reserved_page, erased) == -1 && errno == EBUSY);
    CHECK(flash_erase_block(fd, FLASH_BLOCK_COUNT - 1) == 0);
    CHECK(ubi_get_info(fd, &info) == 0);
    uint32_t used = info.bad_mask | 3U;
    for (size_t i = 0; i < FLASH_BLOCK_COUNT; i++)
        used |= UINT32_C(1) << info.mapping[i];
    for (size_t i = UBI_META_BLOCKS; i < UBI_PEB_COUNT; i++)
        if (!(used & (UINT32_C(1) << i)))
            CHECK(ubi_mark_bad(fd, i) == 0);
    CHECK(ubi_mark_bad(fd, info.mapping[leb]) == -1 && errno == ENOSPC);
    CHECK(flash_erase_block(fd, leb) == -1 && errno == ENOSPC);
    CHECK(fs_mount(fd, &fs) == 0);
    CHECK(fs_read_file(&fs, id, 0, back, sizeof(back), &count) == 0);
    CHECK(count == sizeof(data) && memcmp(data, back, count) == 0);
    ubi_get_stats(&after);
    printf("PASS: ECC, remapping, retirement, wear leveling, metadata rotation, snapshots and spare exhaustion. Erase spread=%" PRIu64 ", corrected=%" PRIu64 "\n",
           maximum - minimum, after.corrected_chunks);
    CHECK(close(fd) == 0);
    return 0;
}
