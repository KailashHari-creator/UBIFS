#define _POSIX_C_SOURCE 200809L
#include "../include/fs_core.h"
#include "../include/fs_store.h"
#include "../include/ubi.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
typedef struct Record {
    PageHeader header;
    size_t slot;
    int live;
} Record;
static int fail_image(void)
{
    errno = EIO;
    return -1;
}
static int sync_fd(int fd)
{
    int result;
    do {
        result = fsync(fd);
    } while (result == -1 && errno == EINTR);
    return result;
}
static int write_exact(int fd, const unsigned char *data, size_t length, off_t offset)
{
    size_t progress = 0;
    while (progress < length) {
        ssize_t result = pwrite(fd, data + progress, length - progress,
                                offset + (off_t)progress);
        if (result > 0)
            progress += (size_t)result;
        else if (result == -1 && errno == EINTR)
            continue;
        else {
            if (result == 0)
                errno = EIO;
            return -1;
        }
    }
    return 0;
}
static int sync_parent(const char *path)
{
    char *copy = strdup(path);
    if (copy == NULL)
        return -1;
    char *slash = strrchr(copy, '/');
    const char *directory = ".";
    if (slash != NULL) {
        if (slash == copy)
            slash[1] = '\0';
        else
            *slash = '\0';
        directory = copy;
    }
    int fd = open(directory, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    int saved = errno;
    free(copy);
    if (fd == -1) {
        errno = saved;
        return -1;
    }
    int result = sync_fd(fd);
    saved = errno;
    if (close(fd) == -1 && result == 0)
        return -1;
    errno = saved;
    return result;
}
static int read_exact(int fd, unsigned char *data, size_t length, off_t offset)
{
    size_t done = 0;
    while (done < length) {
        ssize_t result = pread(fd, data + done, length - done, offset + (off_t)done);
        if (result > 0)
            done += (size_t)result;
        else if (result == -1 && errno == EINTR)
            continue;
        else {
            if (result == 0)
                errno = EIO;
            return -1;
        }
    }
    return 0;
}
static int copy_image(int source, int destination)
{
    struct stat info;
    if (fstat(source, &info) == -1 || ftruncate(destination, info.st_size) == -1)
        return -1;
    unsigned char bytes[FLASH_PAGE_SIZE];
    for (off_t offset = 0; offset < info.st_size;) {
        size_t length = (size_t)(info.st_size - offset);
        if (length > sizeof(bytes))
            length = sizeof(bytes);
        if (read_exact(source, bytes, length, offset) == -1 ||
            write_exact(destination, bytes, length, offset) == -1)
            return -1;
        offset += (off_t)length;
    }
    return 0;
}
static int compare_images(int source, int destination)
{
    struct stat a_info, b_info;
    if (fstat(source, &a_info) == -1 || fstat(destination, &b_info) == -1)
        return -1;
    if (a_info.st_size != b_info.st_size)
        return fail_image();
    unsigned char a[FLASH_PAGE_SIZE], b[FLASH_PAGE_SIZE];
    for (off_t offset = 0; offset < a_info.st_size;) {
        size_t length = (size_t)(a_info.st_size - offset);
        if (length > sizeof(a))
            length = sizeof(a);
        if (read_exact(source, a, length, offset) == -1 ||
            read_exact(destination, b, length, offset) == -1)
            return -1;
        if (memcmp(a, b, length) != 0)
            return fail_image();
        offset += (off_t)length;
    }
    return 0;
}
static int translate(unsigned char *field, const size_t *mapping)
{
    uint64_t old = fs_get_u64_le(field);
    if (old >= FLASH_PAGE_COUNT || mapping[old] == SIZE_MAX)
        return fail_image();
    fs_put_u64_le(field, mapping[old]);
    return 0;
}
static int compact_image(int source, int destination, const FsContext *original,
                           size_t *kept, size_t *garbage)
{
    Record records[FLASH_PAGE_COUNT];
    size_t record_count = 0, occupied = 0;
    unsigned char page[FLASH_PAGE_SIZE], payload[FS_PAYLOAD_SIZE];
    for (size_t slot = FLASH_PAGES_PER_BLOCK;
         slot < FLASH_PAGE_COUNT - FLASH_PAGES_PER_BLOCK; slot++) {
        if (flash_read_page(source, slot, page) == -1) {
            if (errno != EBADMSG)
                return -1;
            occupied++;
            continue;
        }
        size_t byte = 0;
        while (byte < sizeof(page) && page[byte] == 0xFF)
            byte++;
        if (byte == sizeof(page))
            continue;
        occupied++;
        PageHeader header;
        if (fs_load_data_record(source, slot, &header, payload) == -1)
            continue;
        records[record_count++] = (Record){.header = header, .slot = slot};
    }
    for (size_t c = 0; c < record_count; c++) {
        Record *commit = &records[c];
        if (commit->header.record_kind != RECORD_KIND_COMMIT)
            continue;
        PageHeader header;
        if (fs_load_data_record(source, commit->slot, &header, payload) == -1)
            return -1;
        uint64_t first = fs_get_u64_le(payload);
        uint64_t count = fs_get_u64_le(payload + 8);
        if (first == 0 || count == 0 || count > FLASH_PAGE_COUNT ||
            first > UINT64_MAX - count || first + count != header.page_id)
            return fail_image();
        commit->live = 1;
        for (uint64_t id = first; id < first + count; id++) {
            size_t matches = 0;
            for (size_t i = 0; i < record_count; i++)
                if (records[i].header.page_id == id &&
                    records[i].header.transaction_id == header.transaction_id &&
                    records[i].header.record_kind != RECORD_KIND_COMMIT) {
                    records[i].live = 1;
                    matches++;
                }
            if (matches != 1)
                return fail_image();
        }
    }
    size_t order[FLASH_PAGE_COUNT], mapping[FLASH_PAGE_COUNT], count = 0;
    for (size_t i = 0; i < FLASH_PAGE_COUNT; i++)
        mapping[i] = SIZE_MAX;
    for (size_t i = 0; i < record_count; i++) {
        if (!records[i].live)
            continue;
        size_t j = count;
        while (j > 0 &&
               records[order[j - 1]].header.page_id > records[i].header.page_id) {
            order[j] = order[j - 1];
            j--;
        }
        order[j] = i;
        count++;
    }
    for (size_t i = 0; i < count; i++)
        mapping[records[order[i]].slot] = FLASH_PAGES_PER_BLOCK + i;
    int mapped = ubi_detect(source);
    if (mapped == -1)
        return -1;
    if (mapped) {
        if (copy_image(source, destination) == -1)
            return -1;
    } else if (ftruncate(destination, FLASH_IMAGE_SIZE) == -1)
        return -1;
    for (size_t block = 0; block < FLASH_BLOCK_COUNT; block++)
        if (flash_erase_block(destination, block) == -1)
            return -1;
    for (size_t slot = 0; slot < FLASH_PAGE_COUNT; slot++) {
        if (slot >= FLASH_PAGES_PER_BLOCK &&
            slot < FLASH_PAGE_COUNT - FLASH_PAGES_PER_BLOCK)
            continue;
        if (flash_read_page(source, slot, page) == -1)
            return -1;
        if (slot == 0 &&
            fs_encode_watermark(page, original->next_file_id,
                                  original->next_page_id,
                                  original->next_transaction_id) == -1)
            return -1;
        size_t byte = 0;
        while (byte < sizeof(page) && page[byte] == 0xFF)
            byte++;
        if (byte != sizeof(page) &&
            flash_program_page(destination, slot, page) == -1)
            return -1;
    }
    for (size_t i = 0; i < count; i++) {
        Record *record = &records[order[i]];
        PageHeader header;
        if (fs_load_data_record(source, record->slot, &header, payload) == -1)
            return -1;
        if (header.record_kind == RECORD_KIND_INDEX_NODE) {
            uint32_t entries = fs_get_u32_le(payload + 4);
            if (entries == 0 || entries > (FS_INDEX_NODE_ENCODED_SIZE - 16) / 32)
                return fail_image();
            for (size_t j = 0; j < entries; j++)
                if (translate(payload + 16 + j * 32 + 16, mapping) == -1)
                    return -1;
        } else if (header.record_kind == RECORD_KIND_INDEX_ROOT) {
            if (fs_get_u64_le(payload + 8) != 0 &&
                translate(payload, mapping) == -1)
                return -1;
        }
        size_t slot = mapping[record->slot];
        header.data_slot = slot;
        if (fs_store_data_record(destination, slot, &header, payload) == -1)
            return -1;
    }
    *kept = count;
    *garbage = occupied - count;
    return 0;
}
int main(int argc, char **argv)
{
    if (argc != 4 ||
        (strcmp(argv[1], "backup") != 0 && strcmp(argv[1], "restore") != 0 &&
         strcmp(argv[1], "gc") != 0)) {
        fprintf(stderr, "Usage: %s <backup|restore|gc> <source-image> <new-image>\n",
                argv[0]);
        return 1;
    }
    int collecting = strcmp(argv[1], "gc") == 0;
    int source = open(argv[2], O_RDONLY | O_CLOEXEC);
    if (source == -1) {
        perror("Opening source");
        return 1;
    }
    int result = 1, destination = -1, temporary_created = 0;
    char *temporary = NULL;
    if (flock(source, (collecting ? LOCK_EX : LOCK_SH) | LOCK_NB) == -1) {
        perror("Source is in use; unmount it first");
        goto cleanup;
    }
    FsContext original;
    if (fs_mount(source, &original) == -1) {
        perror("Validating source");
        goto cleanup;
    }
    size_t length = strlen(argv[3]);
    if (length > 4096) {
        errno = ENAMETOOLONG;
        perror("Destination");
        goto cleanup;
    }
    temporary = malloc(length + 12);
    if (temporary == NULL) {
        perror("Allocating temporary path");
        goto cleanup;
    }
    snprintf(temporary, length + 12, "%s.tmp.XXXXXX", argv[3]);
    destination = mkstemp(temporary);
    if (destination == -1) {
        perror("Creating temporary image");
        goto cleanup;
    }
    temporary_created = 1;
    size_t kept = 0, garbage = 0;
    int copied = collecting ?
        compact_image(source, destination, &original, &kept, &garbage) :
        copy_image(source, destination);
    if (copied == -1 || sync_fd(destination) == -1 ||
        (!collecting && compare_images(source, destination) == -1)) {
        perror("Writing destination");
        goto cleanup;
    }
    FsContext verified;
    if (fs_mount(destination, &verified) == -1 ||
        verified.last_transaction_id != original.last_transaction_id ||
        verified.next_file_id != original.next_file_id ||
        verified.next_page_id != original.next_page_id ||
        verified.next_transaction_id != original.next_transaction_id ||
        verified.inode_count != original.inode_count ||
        verified.dir_entry_count != original.dir_entry_count ||
        verified.data_entry_count != original.data_entry_count ||
        verified.snapshot_count != original.snapshot_count) {
        fprintf(stderr, "Destination verification failed\n");
        goto cleanup;
    }
    int closed = close(destination);
    destination = -1;
    if (closed == -1) {
        perror("Closing destination");
        goto cleanup;
    }
    if (link(temporary, argv[3]) == -1) {
        perror("Publishing destination; existing files are never overwritten");
        goto cleanup;
    }
    if (unlink(temporary) == -1) {
        perror("Output exists, but temporary link removal failed");
        goto cleanup;
    }
    temporary_created = 0;
    if (sync_parent(argv[3]) == -1) {
        perror("Output exists, but final directory synchronization failed");
        goto cleanup;
    }
    if (collecting)
        printf("GC: kept %zu committed records, reclaimed %zu garbage pages, "
               "%zu free pages. Output: %s\n", kept, garbage,
               (size_t)(FLASH_PAGE_COUNT - 2 * FLASH_PAGES_PER_BLOCK) - kept,
               argv[3]);
    else
        printf("Verified %s created: %s\n", argv[1], argv[3]);
    result = 0;
cleanup:
    if (destination >= 0)
        close(destination);
    if (temporary != NULL) {
        if (temporary_created)
            unlink(temporary);
        free(temporary);
    }
    if (close(source) == -1)
        result = 1;
    return result;
}
