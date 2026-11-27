#ifndef PROJECT_UBI_H
#define PROJECT_UBI_H
#include "flash.h"
#include <stdint.h>
#define UBI_SPARE_BLOCKS 4
#define UBI_META_BLOCKS 2
#define UBI_PEB_COUNT (FLASH_BLOCK_COUNT + UBI_SPARE_BLOCKS + UBI_META_BLOCKS)
#define UBI_OOB_SIZE 32
#define UBI_RAW_PAGE_SIZE (FLASH_PAGE_SIZE + UBI_OOB_SIZE)
#define UBI_RAW_BLOCK_SIZE (UBI_RAW_PAGE_SIZE * FLASH_PAGES_PER_BLOCK)
#define UBI_RAW_IMAGE_SIZE (UBI_PEB_COUNT * UBI_RAW_BLOCK_SIZE)
#define UBI_ERASE_LIMIT UINT64_C(10000)
typedef struct UbiInfo {
    uint64_t generation;
    uint64_t erase_count[UBI_PEB_COUNT];
    uint32_t mapping[FLASH_BLOCK_COUNT];
    uint32_t bad_mask;
} UbiInfo;
typedef struct UbiStats {
    uint64_t page_reads, page_programs, block_erases;
    uint64_t corrected_chunks, uncorrectable_reads;
} UbiStats;
int ubi_format(int fd);
int ubi_detect(int fd);
int ubi_validate(int fd);
int ubi_read_page(int fd, size_t page, unsigned char *buffer);
int ubi_program_page(int fd, size_t page, const unsigned char *buffer);
int ubi_erase_block(int fd, size_t block);
int ubi_mark_bad(int fd, size_t peb);
int ubi_scrub(int fd, size_t block);
int ubi_flip_bit(int fd, size_t peb, size_t page, size_t byte, unsigned int bit);
int ubi_get_info(int fd, UbiInfo *info);
void ubi_get_stats(UbiStats *stats);
#endif
