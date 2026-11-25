#include "../include/fs_format.h"
#include "../include/fs_store.h"
#include "../include/fs_alloc.h"
#include "../include/flash.h"
#include <stdint.h>
#include <errno.h>
#include <string.h>

int fs_allocator_init_fresh (int fd, FsAllocator *allocator)
{
    if(allocator == NULL)
    {
        errno = EINVAL;
        return -1;
    }
    if(fd < 0)
    {
        errno = EBADF;
        return -1;
    }
    FsAllocator temp_allocator;
    for(size_t i = 0; i<FLASH_PAGES_PER_BLOCK; i++)
    {
        temp_allocator.state[i] = FS_PAGE_UNAVAILABLE;
    }
    size_t lastOffset = FLASH_PAGES_PER_BLOCK * (FLASH_BLOCK_COUNT-1);
    for(size_t i = 0; i<FLASH_PAGES_PER_BLOCK; i++)
    {
        temp_allocator.state[lastOffset+i] = FS_PAGE_UNAVAILABLE;
    }
    for (size_t i = FLASH_PAGES_PER_BLOCK; i<lastOffset; i++)
    {    
        unsigned char temp_buffer [FLASH_PAGE_SIZE];
        if(flash_read_page(fd, i, temp_buffer) == -1)
        {
            return -1;
        }
        for (size_t j=0; j<FLASH_PAGE_SIZE; j++)
        {
            if (temp_buffer[j] != 0xff)
            {
                errno = EBUSY;
                return -1;
            }
        }
        temp_allocator.state[i] = FS_PAGE_FREE;
    }
    temp_allocator.next_hint = FLASH_PAGES_PER_BLOCK;
    *allocator = temp_allocator;
    return 0;
}

int fs_reserve_page(FsAllocator *allocator, size_t *slot)
{
    if (allocator == NULL || slot == NULL) {
        errno = EINVAL;
        return -1;
    }
    if (allocator->next_hint >= FLASH_PAGE_COUNT) {
        errno = EINVAL;
        return -1;
    }
    for (size_t i = 0; i < FLASH_PAGE_COUNT; i++) {
        size_t current = (allocator->next_hint + i) % FLASH_PAGE_COUNT;
        if (allocator->state[current] == FS_PAGE_FREE) {
            allocator->state[current] = FS_PAGE_RESERVED;
            *slot = current;
            allocator->next_hint = (current + 1) % FLASH_PAGE_COUNT;
            return 0;
        }
    }
    errno = ENOSPC;
    return -1;
}
int fs_finish_page(FsAllocator *allocator, size_t slot)
{
    if (allocator == NULL || slot >= FLASH_PAGE_COUNT) {
        errno = EINVAL;
        return -1;
    }
    if (allocator->state[slot] != FS_PAGE_RESERVED) {
        errno = EINVAL;
        return -1;
    }
    allocator->state[slot] = FS_PAGE_USED;
    return 0;
}