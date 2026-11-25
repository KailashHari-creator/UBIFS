#ifndef UBIFS_FS_ALLOC_S
#define UBIFS_FS_ALLOC_S

#include "../include/flash.h"

typedef enum 
{
    FS_PAGE_UNAVAILABLE,
    FS_PAGE_FREE,
    FS_PAGE_RESERVED,
    FS_PAGE_USED
} PageState;

/**
 * This map lives in RAM and is different from the records stored in flash
 */
typedef struct FsAllocator 
{
    PageState state[FLASH_PAGE_COUNT];
    size_t next_hint;
} FsAllocator;

int fs_allocator_init_fresh (int fd, FsAllocator *allocator);

int fs_reserve_page(FsAllocator *allocator, size_t *slot);

int fs_finish_page(FsAllocator *allocator, size_t slot);

#endif