#include "../include/fs_format.h"
#include "../include/fs_store.h"
#include "../include/flash.h"
#include <stdint.h>
#include <errno.h>
#include <string.h>

int fs_store_data_record(int fd, size_t header_slot,
                         const PageHeader *header,
                         const unsigned char *payload)
{
    if (header == NULL || payload == NULL) {
        errno = EINVAL;
        return -1;
    }
    if (fd < 0) {
        errno = EBADF;
        return -1;
    }
    if (header_slot >= FLASH_PAGE_COUNT ||
        header->data_slot != header_slot ||
        header->payload_length > FS_PAYLOAD_SIZE) {
        errno = EINVAL;
        return -1;
    }
    if (header_slot < FLASH_PAGES_PER_BLOCK) {
        errno = EPERM;
        return -1;
    }
    PageHeader local = *header;
    local.payload_crc32 = fs_crc32(payload, local.payload_length);
    unsigned char page[FLASH_PAGE_SIZE];
    memset(page, 0xFF, sizeof(page));
    if (fs_encode_page_header(&local, page) == -1)
        return -1;
    memcpy(page + PAGE_HEADER_ENCODED_SIZE, payload, local.payload_length);
    return flash_program_page(fd, header_slot, page);
}
int fs_load_data_record(int fd, size_t header_slot,
                        PageHeader *header,
                        unsigned char *payload)
{
    if (header == NULL || payload == NULL) {
        errno = EINVAL;
        return -1;
    }
    if (fd < 0) {
        errno = EBADF;
        return -1;
    }
    if (header_slot >= FLASH_PAGE_COUNT) {
        errno = EINVAL;
        return -1;
    }
    if (header_slot < FLASH_PAGES_PER_BLOCK) {
        errno = EPERM;
        return -1;
    }
    unsigned char page[FLASH_PAGE_SIZE];
    if (flash_read_page(fd, header_slot, page) == -1)
        return -1;
    PageHeader local;
    if (fs_decode_page_header(page, &local) == -1)
        return -1;
    if (local.data_slot != header_slot) {
        errno = EINVAL;
        return -1;
    }
    const unsigned char *data = page + PAGE_HEADER_ENCODED_SIZE;
    if (fs_crc32(data, local.payload_length) != local.payload_crc32) {
        errno = EBADMSG;
        return -1;
    }
    memcpy(payload, data, FS_PAYLOAD_SIZE);
    *header = local;
    return 0;
}
int fs_append_record(int fd, FsAllocator *allocator,
                     const PageHeader *header,
                     const unsigned char *payload,
                     size_t *stored_header_slot)
{
    if (allocator == NULL || header == NULL || payload == NULL ||
        stored_header_slot == NULL) {
        errno = EINVAL;
        return -1;
    }
    if (fd < 0) {
        errno = EBADF;
        return -1;
    }
    PageHeader local = *header;
    local.data_slot = FLASH_PAGES_PER_BLOCK;
    unsigned char encoded[PAGE_HEADER_ENCODED_SIZE];
    if (fs_encode_page_header(&local, encoded) == -1)
        return -1;
    size_t slot;
    if (fs_reserve_page(allocator, &slot) == -1)
        return -1;
    local.data_slot = slot;
    int result = fs_store_data_record(fd, slot, &local, payload);
    int saved_errno = errno;
    if (fs_finish_page(allocator, slot) == -1)
        return -1;
    if (result == -1) {
        errno = saved_errno;
        return -1;
    }
    *stored_header_slot = slot;
    return 0;
}