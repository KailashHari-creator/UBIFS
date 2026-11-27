#ifndef FS_CORE_UBIFS_
#define FS_CORE_UBIFS_

#include <stddef.h>
#include <stdint.h>
#include "../include/fs_format.h"
#include "../include/fs_alloc.h"

#define FS_MAX_INODES 32
#define FS_MAX_DIR_ENTRIES 64
#define FS_MAX_DATA_ENTRIES FLASH_PAGE_COUNT

typedef struct FsInodeEntry
{
    FsInode inode;
    size_t header_slot;
} FsInodeEntry;

typedef struct FsDirectoryEntry
{
    FsDirEntry entry;
    size_t header_slot;
} FsDirectoryEntry;

typedef struct FsDataEntry
{
    uint64_t file_id;
    uint64_t file_version;
    uint32_t file_page_index;
    uint64_t page_id;
    size_t header_slot;
} FsDataEntry;

typedef struct FsContext
{
    int fd;
    int recovery_required;
    uint64_t index_slot;
    FsAllocator allocator;
    FsInodeEntry inodes[FS_MAX_INODES];
    FsDirectoryEntry dir_entries[FS_MAX_DIR_ENTRIES];
    size_t inode_count;
    size_t dir_entry_count;
    uint64_t next_file_id;
    uint64_t next_page_id;
    uint64_t next_transaction_id;
    FsDataEntry data_entries[FS_MAX_DATA_ENTRIES];
    size_t data_entry_count;
} FsContext;

int fs_find_inode (const FsContext *fs, uint64_t file_id, size_t *index);

int fs_find_dir_entry (const FsContext *fs, uint64_t parent_id, const char *name, size_t name_length, size_t *index);

int fs_context_init_fresh (int fd, FsContext *fs, uint32_t uid, uint32_t gid, uint64_t now);

int fs_create_file (FsContext *fs, uint64_t parent_id, const char *name, size_t name_length, uint16_t permissions, uint32_t uid, uint32_t gid, uint64_t now, uint64_t *create_id);

int fs_find_data_entry (const FsContext *fs, uint64_t file_id, uint64_t file_version, uint32_t file_page_index, size_t *index);

int fs_read_file (const FsContext *fs, uint64_t file_id, uint64_t file_offset, unsigned char* buffer, size_t length, size_t *bytes_read);

int fs_write_file(FsContext *fs, uint64_t file_id, uint64_t file_offset, const unsigned char *buffer, size_t length, uint64_t now, size_t *bytes_written);

int fs_sync(FsContext *fs);

int fs_mkdir(FsContext *fs, uint64_t parent_id, const char *name, size_t name_length, uint16_t permissions, uint32_t uid, uint32_t gid, uint64_t now, uint64_t *create_id);

int fs_lookup_child(const FsContext *fs, uint64_t parent_id, const char *name, size_t name_length, uint64_t *file_id);

int fs_stat(const FsContext *fs, uint64_t file_id, FsInode *result);

int fs_lookup_path(const FsContext *fs, const char *path, uint64_t *file_id);

int fs_readdir(const FsContext *fs, uint64_t directory_id, size_t *cursor, FsDirEntry *result);

int fs_mount(int fd, FsContext *fs);

int fs_truncate_file(FsContext *fs, uint64_t file_id, uint64_t size, uint64_t now);

#endif