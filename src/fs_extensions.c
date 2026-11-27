#define _POSIX_C_SOURCE 200809L
#include "../include/fs_core.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#define CACHE_FILES 8
#define CACHE_BYTES FLASH_IMAGE_SIZE
typedef struct DirtyFile {
    uint64_t id, now;
    size_t length, low, high;
    unsigned char *data;
} DirtyFile;
struct FsWriteback {
    DirtyFile files[CACHE_FILES];
    size_t bytes;
};
static int error(int value)
{
    errno = value;
    return -1;
}
static DirtyFile *dirty(const FsContext *fs, uint64_t id)
{
    if (fs == NULL || fs->writeback == NULL || fs->read_only)
        return NULL;
    for (size_t i = 0; i < CACHE_FILES; i++)
        if (fs->writeback->files[i].id == id)
            return &fs->writeback->files[i];
    return NULL;
}
int fs_sync(FsContext *fs)
{
    if (fs == NULL)
        return error(EINVAL);
    if (fs->fd < 0)
        return error(EBADF);
    if (fs->recovery_required)
        return error(EIO);
    if (fs->read_only)
        return 0;
    if (fs->writeback != NULL)
        for (size_t i = 0; i < CACHE_FILES; i++) {
            DirtyFile *entry = &fs->writeback->files[i];
            if (entry->id == 0)
                continue;
            size_t written;
            if (fs_commit_write(fs, entry->id, entry->low, entry->data + entry->low,
                                 entry->high - entry->low,
                                 entry->now, &written) == -1)
                return -1;
            if (written != entry->high - entry->low)
                return error(EIO);
            fs->writeback->bytes -= entry->length;
            free(entry->data);
            *entry = (DirtyFile){0};
        }
    return fs_device_sync(fs);
}
int fs_set_writeback(FsContext *fs, int enabled)
{
    if (fs == NULL)
        return error(EINVAL);
    if (fs->fd < 0)
        return error(EBADF);
    if (fs->read_only || fs->recovery_required)
        return error(EROFS);
    if (!enabled) {
        if (fs_sync(fs) == -1)
            return -1;
        free(fs->writeback);
        fs->writeback = NULL;
    } else if (fs->writeback == NULL) {
        fs->writeback = calloc(1, sizeof(*fs->writeback));
        if (fs->writeback == NULL)
            return -1;
    }
    return 0;
}
int fs_stat(const FsContext *fs, uint64_t id, FsInode *inode)
{
    if (fs_disk_stat(fs, id, inode) == -1)
        return -1;
    DirtyFile *entry = dirty(fs, id);
    if (entry != NULL) {
        inode->size = entry->length;
        inode->mtime = entry->now;
        inode->ctime = entry->now;
    }
    return 0;
}
int fs_read_file(const FsContext *fs, uint64_t id, uint64_t offset,
                   unsigned char *buffer, size_t length, size_t *read_count)
{
    if (fs == NULL || read_count == NULL || (length && buffer == NULL))
        return error(EINVAL);
    *read_count = 0;
    if (fs->fd < 0)
        return error(EBADF);
    DirtyFile *entry = dirty(fs, id);
    if (entry == NULL)
        return fs_disk_read(fs, id, offset, buffer, length, read_count);
    if (offset >= entry->length || length == 0)
        return 0;
    size_t amount = entry->length - (size_t)offset;
    if (amount > length)
        amount = length;
    memcpy(buffer, entry->data + (size_t)offset, amount);
    *read_count = amount;
    return 0;
}
int fs_write_file(FsContext *fs, uint64_t id, uint64_t offset,
                    const unsigned char *buffer, size_t length,
                    uint64_t now, size_t *written)
{
    if (fs == NULL || written == NULL || (length && buffer == NULL))
        return error(EINVAL);
    *written = 0;
    if (fs->fd < 0)
        return error(EBADF);
    if (fs->read_only || fs->recovery_required)
        return error(EROFS);
    FsInode inode;
    if (fs_stat(fs, id, &inode) == -1)
        return -1;
    if (inode.type != FS_TYPE_REGULAR)
        return error(inode.type == FS_TYPE_DIRECTORY ? EISDIR : EINVAL);
    if (!length)
        return 0;
    if (offset > UINT64_MAX - length)
        return error(EOVERFLOW);
    if (fs->writeback == NULL)
        return fs_commit_write(fs, id, offset, buffer, length, now, written);
    uint64_t end = offset + length;
    uint64_t total = inode.size > end ? inode.size : end;
    if (total > CACHE_BYTES)
        return error(EFBIG);
    DirtyFile *entry = dirty(fs, id);
    size_t previous = entry == NULL ? 0 : entry->length;
    size_t slot = 0;
    while (slot < CACHE_FILES && fs->writeback->files[slot].id != 0)
        slot++;
    if (fs->writeback->bytes - previous + (size_t)total > CACHE_BYTES ||
        (entry == NULL && slot == CACHE_FILES)) {
        if (fs_sync(fs) == -1)
            return -1;
        entry = NULL;
        previous = 0;
        slot = 0;
        if (fs_disk_stat(fs, id, &inode) == -1)
            return -1;
    }
    unsigned char *data = calloc(1, (size_t)total);
    if (data == NULL)
        return -1;
    if (entry != NULL)
        memcpy(data, entry->data, entry->length);
    else if (inode.size != 0) {
        size_t count;
        if (fs_disk_read(fs, id, 0, data, (size_t)inode.size, &count) == -1 ||
            count != inode.size) {
            free(data);
            return error(EIO);
        }
    }
    memcpy(data + (size_t)offset, buffer, length);
    if (entry == NULL)
        entry = &fs->writeback->files[slot];
    size_t low = (size_t)offset, high = (size_t)end;
    if (entry->id != 0) {
        if (entry->low < low) low = entry->low;
        if (entry->high > high) high = entry->high;
    }
    free(entry->data);
    *entry = (DirtyFile){id, now, (size_t)total, low, high, data};
    fs->writeback->bytes += (size_t)total - previous;
    *written = length;
    return 0;
}
int fs_truncate_file(FsContext *fs, uint64_t id, uint64_t size, uint64_t now)
{
    if (fs_sync(fs) == -1)
        return -1;
    return fs_commit_truncate(fs, id, size, now);
}
int fs_readlink(const FsContext *fs, uint64_t id, char *buffer,
                  size_t capacity, size_t *length)
{
    if (length == NULL || (capacity && buffer == NULL))
        return error(EINVAL);
    *length = 0;
    FsInode inode;
    if (fs_disk_stat(fs, id, &inode) == -1)
        return -1;
    if (inode.type != FS_TYPE_SYMLINK)
        return error(EINVAL);
    return fs_disk_read(fs, id, 0, (unsigned char *)buffer, capacity, length);
}
int fs_lookup_path_follow(const FsContext *fs, const char *path,
                            int follow_final, uint64_t *id)
{
    if (fs == NULL || path == NULL || id == NULL || path[0] != '/')
        return error(EINVAL);
    if (strlen(path) >= 4096)
        return error(ENAMETOOLONG);
    char todo[4096];
    strcpy(todo, path);
    uint64_t current = 1;
    unsigned int followed = 0;
    for (;;) {
        char *start = todo;
        while (*start == '/')
            start++;
        if (*start == '\0') {
            *id = current;
            return 0;
        }
        FsInode directory;
        if (fs_disk_stat(fs, current, &directory) == -1)
            return -1;
        if (directory.type != FS_TYPE_DIRECTORY)
            return error(ENOTDIR);
        char *end = start;
        while (*end && *end != '/')
            end++;
        size_t length = (size_t)(end - start);
        if (length > FS_NAME_MAX)
            return error(ENAMETOOLONG);
        int separator = *end == '/';
        char name[FS_NAME_MAX + 1];
        memcpy(name, start, length);
        name[length] = '\0';
        while (*end == '/')
            end++;
        char rest[4096];
        strcpy(rest, end);
        if (strcmp(name, ".") == 0) {
            strcpy(todo, rest);
            continue;
        }
        if (strcmp(name, "..") == 0) {
            if (current != 1) {
                uint64_t parent = 0;
                size_t matches = 0;
                for (size_t i = 0; i < fs->dir_entry_count; i++)
                    if (fs->dir_entries[i].entry.target_id == current) {
                        parent = fs->dir_entries[i].entry.parent_id;
                        matches++;
                    }
                if (matches != 1 || parent == 0)
                    return error(EIO);
                current = parent;
            }
            strcpy(todo, rest);
            continue;
        }
        uint64_t child;
        if (fs_lookup_child(fs, current, name, length, &child) == -1)
            return -1;
        FsInode inode;
        if (fs_disk_stat(fs, child, &inode) == -1)
            return -1;
        if (inode.type == FS_TYPE_SYMLINK &&
            (follow_final || *rest || separator)) {
            if (++followed > 40)
                return error(ELOOP);
            char target[4096];
            size_t used;
            if (fs_readlink(fs, child, target, sizeof(target) - 1, &used) == -1)
                return -1;
            if (used == 0 || used >= sizeof(target))
                return error(ENAMETOOLONG);
            target[used] = '\0';
            if (used + (*rest || separator ? 1 : 0) + strlen(rest) >= sizeof(todo))
                return error(ENAMETOOLONG);
            strcpy(todo, target);
            if (*rest || separator)
                strcat(todo, "/");
            strcat(todo, rest);
            if (target[0] == '/')
                current = 1;
            continue;
        }
        if (separator && inode.type != FS_TYPE_DIRECTORY)
            return error(ENOTDIR);
        current = child;
        strcpy(todo, rest);
    }
}
int fs_lookup_path(const FsContext *fs, const char *path, uint64_t *id)
{
    return fs_lookup_path_follow(fs, path, 1, id);
}
