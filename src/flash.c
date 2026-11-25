#define _POSIX_C_SOURCE 200809L
#include "../include/flash.h"
#include <errno.h>
#include <unistd.h>
#include <string.h>

int flash_read_page (int fd, size_t page_number, unsigned char* buffer)
{
    if (page_number >= FLASH_PAGE_COUNT || buffer == NULL)
    {
        errno = EINVAL;
        return -1;
    }
    if(fd < 0)
    {
        errno = EBADF;
        return -1;
    }
    off_t offset = page_number * FLASH_PAGE_SIZE;
    size_t progress = 0;
    while (progress < FLASH_PAGE_SIZE)
    {
        ssize_t result = pread(fd, buffer+progress, FLASH_PAGE_SIZE-progress, offset+progress);
        if (result > 0)
            progress+=result;
        else if (result == -1 && errno == EINTR)
        {
            continue;
        }
        else if (result == 0)
        {
            errno = EIO;
            return -1;
        }
        else
        {
            return -1;
        }
    }
    return 0;
}

int flash_program_page (int fd, size_t page_number, unsigned char* buffer)
{
    if (page_number >= FLASH_PAGE_COUNT || buffer == NULL)
    {
        errno = EINVAL;
        return -1;
    }
    if(fd < 0)
    {
        errno = EBADF;
        return -1;
    }
    unsigned char temp_buffer[FLASH_PAGE_SIZE];
    if(flash_read_page(fd, page_number, temp_buffer) == -1)
    {
        return -1;
    }
    for (size_t i=0; i<FLASH_PAGE_SIZE; i++)
    {
        if (temp_buffer[i] != 0xff)
        {
            errno = EBUSY;
            return -1;
        }
    }
    off_t offset = page_number * FLASH_PAGE_SIZE;
    size_t progress = 0;
    while (progress < FLASH_PAGE_SIZE)
    {
        ssize_t result = pwrite(fd, buffer+progress, FLASH_PAGE_SIZE-progress, offset+progress);
        if (result > 0)
            progress+=result;
        else if (result == -1 && errno == EINTR)
        {
            continue;
        }
        else if (result == 0)
        {
            errno = EIO;
            return -1;
        }
        else
        {
            return -1;
        }
    }
    return 0;
}

int flash_erase_block (int fd, size_t block_number)
{
    if (block_number >= FLASH_BLOCK_COUNT)
    {
        errno = EINVAL;
        return -1;
    }
    if(fd < 0)
    {
        errno = EBADF;
        return -1;
    }
    unsigned char buffer [FLASH_PAGE_SIZE];
    memset(buffer, 0xFF, sizeof(buffer));
    off_t block_offset = block_number * FLASH_BLOCK_SIZE;
    for (size_t i=0; i<FLASH_PAGES_PER_BLOCK; i++)
    {
        off_t offset = block_offset + i * FLASH_PAGE_SIZE;
        size_t progress = 0;
        while (progress < FLASH_PAGE_SIZE)
        {
            ssize_t result = pwrite(fd, buffer+progress, FLASH_PAGE_SIZE-progress, offset+progress);
            if (result > 0)
                progress+=result;
            else if (result == -1 && errno == EINTR)
            {
                continue;
            }
            else if (result == 0)
            {
                errno = EIO;
                return -1;
            }
            else
            {
                return -1;
            }
        }
    }
    return 0;
}