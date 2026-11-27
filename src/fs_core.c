#include "../include/fs_format.h"
#include "../include/fs_store.h"
#include "../include/flash.h"
#include "../include/fs_index.h"
#include "../include/fs_core.h"
#include <stdint.h>
#include <errno.h>
#include <string.h>
#include <math.h>
#include <unistd.h>

int fs_find_inode (const FsContext *fs, uint64_t file_id, size_t *index)
{
    if(fs == NULL || index == NULL || file_id == 0)
    {
        errno = EINVAL;
        return -1;
    }
    if(fs->inode_count > FS_MAX_INODES)
    {
        errno = EINVAL;
        return -1;
    }
    for(size_t i=0; i<fs->inode_count; i++)
    {
        if(fs->inodes[i].inode.file_id == file_id)
        {
            *index = i;
            return 0;
        }
    }
    errno = ENOENT;
    return -1;
}

int fs_find_dir_entry (const FsContext *fs, uint64_t parent_id, const char *name, size_t name_length, size_t *index)
{
    if(fs == NULL || name == NULL || index == NULL || name_length > FS_NAME_MAX || name_length ==0 || parent_id == 0)
    {
        errno = EINVAL;
        return -1;
    }
    for(size_t i=0; i<name_length; i++)
        if(name[i] == '/' || name[i] == '\0')
        {
            errno = EINVAL;
            return -1;
        }
    if ((name_length == 1 && name[0] == '.') || (name_length == 2 && name[0] == name[1] && name[0] == '.'))
    {
        errno = EINVAL;
        return -1;
    }
    if(fs->dir_entry_count > FS_MAX_DIR_ENTRIES)
    {
        errno = EINVAL;
        return -1;
    }
    size_t parent_index;
    if (fs_find_inode(fs, parent_id, &parent_index) != 0)
    {
        return -1;
    }
    if(fs->inodes[parent_index].inode.type != FS_TYPE_DIRECTORY)
    {
        errno = ENOTDIR;
        return -1;
    }
    for(size_t i=0; i<fs->dir_entry_count; i++)
    {
        if(fs->dir_entries[i].entry.parent_id == parent_id && fs->dir_entries[i].entry.name_length == name_length && memcmp(fs->dir_entries[i].entry.name, name, name_length) == 0)
        {
            *index = i;
            return 0;
        }
    }
    errno = ENOENT;
    return -1;
}

int fs_raw_context_init_fresh (int fd, FsContext *fs, uint32_t uid, uint32_t gid, uint64_t now)
{
    if(fs == NULL)
    {
        errno = EINVAL;
        return -1;
    }
    if(fd < 0)
    {
        errno = EBADF;
        return -1;
    }
    FsContext fs_temp = {0};
    fs_temp.fd = fd;
    Superblock sb;
    unsigned char buffer [FLASH_PAGE_SIZE];
    if(flash_read_page(fd, 0, buffer) != 0)
    {
        return -1;
    }
    if(fs_decode_superblock(buffer, &sb) != 0)
    {
        return -1;
    }
    if(fs_allocator_init_fresh(fd, &fs_temp.allocator) != 0)
    {
        return -1;
    }
    FsInode root;
    root.file_id = 1;
    root.file_version = 1;
    root.size = 0;
    root.atime = now;
    root.mtime = now;
    root.ctime = now;
    root.type = FS_TYPE_DIRECTORY;
    root.permissions = 0755;
    root.uid = uid;
    root.gid = gid;
    root.link_count = 2;
    unsigned char root_payload_buffer [INODE_ENCODED_SIZE];
    if(fs_encode_inode(&root, root_payload_buffer) != 0)
    {
        return -1;
    }
    PageHeader root_ph = {0};
    root_ph.magic = PH_MAGIC;
    root_ph.format_version = FORMAT_VERSION;
    root_ph.record_kind = RECORD_KIND_INODE;
    root_ph.page_id = 1;
    root_ph.file_id = root.file_id;
    root_ph.file_version = root.file_version;
    root_ph.transaction_id = 1;
    root_ph.file_page_index = 0;
    root_ph.payload_length = INODE_ENCODED_SIZE;
    size_t root_header_slot;
    if(fs_append_record(fd, &fs_temp.allocator, &root_ph, root_payload_buffer, &root_header_slot) != 0)
    {
        return -1;
    }
    fs_temp.inodes[0].inode = root;
    fs_temp.inodes[0].header_slot = root_header_slot;
    fs_temp.inode_count = 1;
    fs_temp.dir_entry_count = 0;
    fs_temp.next_file_id = 2;
    fs_temp.next_page_id = 2;
    fs_temp.next_transaction_id = 2;
    *fs = fs_temp;
    return 0;
}

static int fs_create_node(FsContext *fs, uint64_t parent_id, const char *name, size_t name_length, uint16_t permissions, uint32_t uid, uint32_t gid, uint64_t now, uint64_t *create_id, uint16_t type)
{
    if (fs == NULL || name == NULL || create_id == NULL)
    {
        errno = EINVAL;
        return -1;
    }
    if (fs->fd < 0)
    {
        errno = EBADF;
        return -1;
    }
    if (fs->inode_count > FS_MAX_INODES || fs->dir_entry_count > FS_MAX_DIR_ENTRIES)
    {
        errno = EINVAL;
        return -1;
    }
    if (fs->inode_count == FS_MAX_INODES || fs->dir_entry_count == FS_MAX_DIR_ENTRIES)
    {
        errno = ENOSPC;
        return -1;
    }
    if (permissions > 07777 || (type != FS_TYPE_REGULAR && type != FS_TYPE_DIRECTORY))
    {
        errno = EINVAL;
        return -1;
    }
    size_t parent_index;
    if (fs_find_inode(fs, parent_id, &parent_index) != 0)
    {
        return -1;
    }
    if (fs->inodes[parent_index].inode.type != FS_TYPE_DIRECTORY)
    {
        errno = ENOTDIR;
        return -1;
    }
    size_t index_temp;
    int res = fs_find_dir_entry(fs, parent_id, name, name_length, &index_temp);
    if (res == 0)
    {
        errno = EEXIST;
        return -1;
    }
    if (res == -1 && errno != ENOENT)
    {
        return -1;
    }
    FsInode newInode = {0};
    newInode.file_id = fs->next_file_id;
    newInode.file_version = 1;
    newInode.size = 0;
    newInode.type = type;
    newInode.link_count = type == FS_TYPE_DIRECTORY ? 2 : 1;
    newInode.uid = uid;
    newInode.gid = gid;
    newInode.permissions = permissions;
    newInode.atime = now;
    newInode.mtime = now;
    newInode.ctime = now;
    FsInode parent_local = fs->inodes[parent_index].inode;
    if (fs->next_file_id == 0 || fs->next_file_id == UINT64_MAX ||
    fs->next_transaction_id == 0 || fs->next_transaction_id == UINT64_MAX ||
    fs->next_page_id == 0 || fs->next_page_id > UINT64_MAX - 3 ||
    fs->inodes[parent_index].inode.file_version == UINT64_MAX) 
    {
        errno = EOVERFLOW;
        return -1;
    }
    if (type == FS_TYPE_DIRECTORY) 
    {
        if (parent_local.link_count >= UINT32_MAX) {
            errno = EMLINK;
            return -1;
        }
        parent_local.link_count++;
    }
    parent_local.file_version++;
    parent_local.mtime = now;
    parent_local.ctime = now;
    FsDirectoryEntry local_de = {0};
    local_de.entry.parent_id = parent_id;
    local_de.entry.name_length = name_length;
    local_de.entry.target_id = newInode.file_id;
    memcpy(local_de.entry.name, name, name_length);
    PageHeader inodeHeader = {0};
    PageHeader dirHeader = {0};
    PageHeader parentHeader = {0};
    inodeHeader.magic = PH_MAGIC;
    dirHeader.magic = PH_MAGIC;
    parentHeader.magic = PH_MAGIC;
    inodeHeader.format_version = FORMAT_VERSION;
    dirHeader.format_version = FORMAT_VERSION;
    parentHeader.format_version = FORMAT_VERSION;
    inodeHeader.record_kind = RECORD_KIND_INODE;
    dirHeader.record_kind = RECORD_KIND_DIR_ENTRY;
    parentHeader.record_kind = RECORD_KIND_INODE;
    inodeHeader.page_id = (fs->next_page_id);
    parentHeader.page_id = 1+(fs->next_page_id);
    dirHeader.page_id = 2+(fs->next_page_id);
    inodeHeader.file_id = newInode.file_id;
    parentHeader.file_id = parent_id;
    dirHeader.file_id = parent_id;
    inodeHeader.file_page_index = 0;
    dirHeader.file_page_index = 0;
    parentHeader.file_page_index = 0; 
    inodeHeader.transaction_id = (fs->next_transaction_id);
    parentHeader.transaction_id = (fs->next_transaction_id);
    dirHeader.transaction_id = (fs->next_transaction_id);   
    inodeHeader.file_version = 1;
    dirHeader.file_version = parent_local.file_version;
    parentHeader.file_version = parent_local.file_version;
    inodeHeader.payload_length = INODE_ENCODED_SIZE;
    parentHeader.payload_length = INODE_ENCODED_SIZE;
    dirHeader.payload_length = FS_DIR_ENTRY_ENCODED_SIZE;
    unsigned char newInode_payload [INODE_ENCODED_SIZE];
    unsigned char parent_local_payload [INODE_ENCODED_SIZE];
    unsigned char local_de_payload [FS_DIR_ENTRY_ENCODED_SIZE];
    if(fs_encode_inode(&newInode, newInode_payload) != 0)
    {
        return -1;
    }
    if(fs_encode_inode(&parent_local, parent_local_payload) != 0)
    {
        return -1;
    }
    if(fs_encode_dir_entry(&local_de.entry, local_de_payload) != 0)
    {
        return -1;
    }
    fs->next_file_id++;
    fs->next_transaction_id++;
    fs->next_page_id += 3;
    size_t inodeSlot;
    size_t parentSlot;
    size_t dirSlot;
    if (fs_append_record(fs->fd, &fs->allocator, &inodeHeader, newInode_payload, &inodeSlot) == -1)
    {
        return -1;
    }
    if (fs_append_record(fs->fd, &fs->allocator, &parentHeader, parent_local_payload, &parentSlot) == -1)
    {
        return -1;
    }
    if (fs_append_record(fs->fd, &fs->allocator, &dirHeader, local_de_payload, &dirSlot) == -1)
    {
        return -1;
    }
    fs->inodes[parent_index].inode = parent_local;
    fs->inodes[parent_index].header_slot = parentSlot;
    fs->dir_entries[fs->dir_entry_count].entry = local_de.entry;
    fs->dir_entries[fs->dir_entry_count].header_slot = dirSlot;
    fs->dir_entry_count++;
    fs->inodes[fs->inode_count].inode = newInode;
    fs->inodes[fs->inode_count].header_slot = inodeSlot;
    fs->inode_count++;
    *create_id = newInode.file_id;
    return 0;
}

int fs_raw_create_file(FsContext *fs, uint64_t parent_id, const char *name, size_t name_length, uint16_t permissions, uint32_t uid, uint32_t gid, uint64_t now, uint64_t *create_id)
{
    return fs_create_node(fs, parent_id, name, name_length, permissions, uid, gid, now, create_id, FS_TYPE_REGULAR);
}

int fs_raw_mkdir(FsContext *fs, uint64_t parent_id, const char *name, size_t name_length, uint16_t permissions, uint32_t uid, uint32_t gid, uint64_t now, uint64_t *create_id)
{
    return fs_create_node(fs, parent_id, name, name_length, permissions, uid, gid, now, create_id, FS_TYPE_DIRECTORY);
}

int fs_lookup_child(const FsContext *fs, uint64_t parent_id, const char *name, size_t name_length, uint64_t *file_id)
{
    if (fs == NULL || file_id == NULL) 
    {
        errno = EINVAL;
        return -1;
    }
    size_t entry_index;
    if (fs_find_dir_entry(fs, parent_id, name, name_length, &entry_index) == -1)
    {
        return -1;
    }
    uint64_t target = fs->dir_entries[entry_index].entry.target_id;
    size_t inode_index;
    if (fs_find_inode(fs, target, &inode_index) == -1) 
    {
        if (errno == ENOENT || target == 0)
        {
            errno = EIO;
            return -1;
        }
    }
    *file_id = target;
    return 0;
}

int fs_find_data_entry (const FsContext *fs, uint64_t file_id, uint64_t file_version, uint32_t file_page_index, size_t *index)
{
    if (fs == NULL || index == NULL)
    {
        errno = EINVAL;
        return -1;
    }
    if (file_id == 0 || file_version == 0)
    {
        errno = EINVAL;
        return -1;
    }
    if (fs->data_entry_count > FS_MAX_DATA_ENTRIES)
    {
        errno = EINVAL;
        return -1;
    }
    for(size_t i = 0; i<fs->data_entry_count; i++)
    {
        if(fs->data_entries[i].file_id == file_id && fs->data_entries[i].file_version == file_version && fs->data_entries[i].file_page_index == file_page_index)
        {
            *index = i;
            return 0;
        }
    }
    errno = ENOENT;
    return -1;
}

int fs_read_file (const FsContext *fs, uint64_t file_id, uint64_t file_offset, unsigned char* buffer, size_t length, size_t *bytes_read)
{
    if (fs == NULL || bytes_read == NULL || (length != 0 && buffer == NULL)) 
    {
        errno = EINVAL;
        return -1;
    }
    *bytes_read = 0;
    if (fs->fd < 0) 
    {
        errno = EBADF;
        return -1;
    }
    size_t index;
    if (fs_find_inode(fs, file_id, &index) == -1)
        return -1;
    const FsInode *inode = &fs->inodes[index].inode;
    if (inode->type == FS_TYPE_DIRECTORY) 
    {
        errno = EISDIR;
        return -1;
    }
    if (inode->type != FS_TYPE_REGULAR) 
    {
        errno = EINVAL;
        return -1;
    }
    if (length == 0 || file_offset >= inode->size)
        return 0;
    uint64_t remaining = inode->size - file_offset;
    size_t toCopy = length;
    if (remaining < length)
        toCopy = (size_t)remaining;
    unsigned char local_buffer[FS_PAYLOAD_SIZE];
    PageHeader local_header;
    while (*bytes_read < toCopy) {
        uint64_t position = file_offset + *bytes_read;
        uint64_t pageIndex = position / FS_PAYLOAD_SIZE;
        if (pageIndex > UINT32_MAX) {
            errno = EOVERFLOW;
            return -1;
        }
        size_t payloadOffset = (size_t)(position % FS_PAYLOAD_SIZE);
        size_t bytesPageRem = FS_PAYLOAD_SIZE - payloadOffset;
        size_t chunk = toCopy - *bytes_read;
        if (chunk > bytesPageRem)
            chunk = bytesPageRem;
        FsDataEntry indexed;
        if (fs_index_lookup(fs, file_id, (uint32_t)pageIndex, &indexed) == -1) {
            if (errno == ENOENT)
                errno = EIO;
            return -1;
        }
        const FsDataEntry *entry = &indexed;
        if (fs_load_data_record(fs->fd, entry->header_slot,
                                &local_header, local_buffer) == -1)
            return -1;
        if (local_header.record_kind != RECORD_KIND_FILE_DATA ||
            local_header.file_id != file_id ||
            local_header.file_page_index != (uint32_t)pageIndex ||
            local_header.page_id != entry->page_id ||
            local_header.file_version == 0 ||
            local_header.file_version > inode->file_version ||
            local_header.payload_length < payloadOffset + chunk) {
            errno = EIO;
            return -1;
        }
        memcpy(buffer + *bytes_read, local_buffer + payloadOffset, chunk);
        *bytes_read += chunk;
    }
    return 0;
}

int fs_raw_write_file(FsContext *fs, uint64_t file_id, uint64_t file_offset, const unsigned char *buffer, size_t length, uint64_t now, size_t *bytes_written)
{
    if (fs == NULL || bytes_written == NULL || (length != 0 && buffer == NULL)) 
    {
        errno = EINVAL;
        return -1;
    }
    *bytes_written = 0;
    if (fs->fd < 0) 
    {
        errno = EBADF;
        return -1;
    }
    if (fs->data_entry_count > FS_MAX_DATA_ENTRIES) 
    {
        errno = EINVAL;
        return -1;
    }
    size_t inode_index;
    if (fs_find_inode(fs, file_id, &inode_index) == -1)
    {
        return -1;
    }
    FsInode old = fs->inodes[inode_index].inode;
    if (old.type == FS_TYPE_DIRECTORY) 
    {
        errno = EISDIR;
        return -1;
    }
    if (old.type != FS_TYPE_REGULAR) 
    {
        errno = EINVAL;
        return -1;
    }
    if (length == 0)
    {
        return 0;
    }
    if (length > UINT64_MAX - file_offset) 
    {
        errno = EOVERFLOW;
        return -1;
    }
    uint64_t end = file_offset + length;
    uint64_t new_size = old.size > end ? old.size : end;
    uint64_t page_count = 1 + (new_size - 1) / FS_PAYLOAD_SIZE;
    if (page_count - 1 > UINT32_MAX) 
    {
        errno = EFBIG;
        return -1;
    }
    if (page_count > FS_MAX_DATA_ENTRIES - fs->data_entry_count) 
    {
        errno = ENOSPC;
        return -1;
    }
    if (old.file_version == 0 || old.file_version == UINT64_MAX || fs->next_transaction_id == 0 || fs->next_transaction_id == UINT64_MAX || fs->next_page_id == 0) 
    {
        errno = EOVERFLOW;
        return -1;
    }
    FsDataEntry pending[FS_MAX_DATA_ENTRIES];
    size_t changed = 0;
    unsigned char payload[FS_PAYLOAD_SIZE];
    for (size_t i = 0; i < (size_t)page_count; i++) 
    {
        uint64_t start = (uint64_t)i * FS_PAYLOAD_SIZE;
        size_t new_length = (size_t)(new_size - start);
        if (new_length > FS_PAYLOAD_SIZE)
        {
            new_length = FS_PAYLOAD_SIZE;
        }
        size_t old_length = 0;
        size_t old_index = 0;
        if (start < old.size) 
        {
            old_length = (size_t)(old.size - start > FS_PAYLOAD_SIZE ? FS_PAYLOAD_SIZE : old.size - start);
            size_t read_count;
            if (fs_read_file(fs, file_id, start, payload, old_length, &read_count) == -1)
            {
                return -1;
            }
            if (read_count != old_length) 
            {
                errno = EIO;
                return -1;
            }
            if (fs_find_data_entry(fs, file_id, old.file_version, (uint32_t)i, &old_index) == -1)
            {
                return -1;
            }
        }
        int modified = (start < end && start + new_length > file_offset) || new_length != old_length;
        pending[i] = (FsDataEntry){0};
        if (!modified)
        {
            pending[i] = fs->data_entries[old_index];
        }
        else
        {
            changed++;
        }
        pending[i].file_id = file_id;
        pending[i].file_version = old.file_version + 1;
        pending[i].file_page_index = (uint32_t)i;
    }
    uint64_t record_count = (uint64_t)changed + 1;
    if (fs->next_page_id > UINT64_MAX - record_count) 
    {
        errno = EOVERFLOW;
        return -1;
    }
    size_t free_count = 0;
    for (size_t i = FLASH_PAGES_PER_BLOCK; i < FLASH_PAGE_COUNT - FLASH_PAGES_PER_BLOCK; i++)
    {
        if (fs->allocator.state[i] == FS_PAGE_FREE)
        {
            free_count++;
        }
    }
    if (free_count < record_count) 
    {
        errno = ENOSPC;
        return -1;
    }
    FsInode updated = old;
    updated.file_version++;
    updated.size = new_size;
    updated.mtime = now;
    updated.ctime = now;
    unsigned char inode_payload[INODE_ENCODED_SIZE];
    if (fs_encode_inode(&updated, inode_payload) == -1)
    {
        return -1;
    }
    uint64_t page_id = fs->next_page_id;
    uint64_t transaction_id = fs->next_transaction_id;
    fs->next_page_id += record_count;
    fs->next_transaction_id++;
    for (size_t i = 0; i < (size_t)page_count; i++) 
    {
        uint64_t start = (uint64_t)i * FS_PAYLOAD_SIZE;
        size_t new_length = (size_t)(new_size - start);
        if (new_length > FS_PAYLOAD_SIZE)
        {
            new_length = FS_PAYLOAD_SIZE;
        }
        size_t old_length = 0;
        if (start < old.size)
        {
            old_length = (size_t)(old.size - start > FS_PAYLOAD_SIZE ? FS_PAYLOAD_SIZE : old.size - start);
        }
        int modified = (start < end && start + new_length > file_offset) || new_length != old_length;
        if (!modified)
        {
            continue;
        }
        memset(payload, 0, sizeof(payload));
        if (old_length != 0) 
        {
            size_t read_count;
            if (fs_read_file(fs, file_id, start, payload, old_length, &read_count) == -1)
            {
                return -1;
            }
            if (read_count != old_length) 
            {
                errno = EIO;
                return -1;
            }
        }
        uint64_t copy_start = start > file_offset ? start : file_offset;
        uint64_t copy_end = start + new_length < end ?
                            start + new_length : end;
        if (copy_start < copy_end)
            memcpy(payload + (size_t)(copy_start - start),
                   buffer + (size_t)(copy_start - file_offset),
                   (size_t)(copy_end - copy_start));
        PageHeader header = {0};
        header.magic = PH_MAGIC;
        header.format_version = FORMAT_VERSION;
        header.record_kind = RECORD_KIND_FILE_DATA;
        header.page_id = page_id++;
        header.file_id = file_id;
        header.file_version = updated.file_version;
        header.transaction_id = transaction_id;
        header.file_page_index = (uint32_t)i;
        header.payload_length = (uint32_t)new_length;
        size_t slot;
        if (fs_append_record(fs->fd, &fs->allocator, &header, payload, &slot) == -1)
        {
            return -1;
        }
        pending[i].page_id = header.page_id;
        pending[i].header_slot = slot;
    }
    PageHeader header = {0};
    header.magic = PH_MAGIC;
    header.format_version = FORMAT_VERSION;
    header.record_kind = RECORD_KIND_INODE;
    header.page_id = page_id;
    header.file_id = file_id;
    header.file_version = updated.file_version;
    header.transaction_id = transaction_id;
    header.payload_length = INODE_ENCODED_SIZE;
    size_t inode_slot;
    if (fs_append_record(fs->fd, &fs->allocator, &header, inode_payload, &inode_slot) == -1)
    {
        return -1;
    }
    memcpy(fs->data_entries + fs->data_entry_count, pending, (size_t)page_count * sizeof(pending[0]));
    fs->data_entry_count += (size_t)page_count;
    fs->inodes[inode_index].inode = updated;
    fs->inodes[inode_index].header_slot = inode_slot;
    *bytes_written = length;
    return 0;
}
int fs_sync(FsContext *fs)
{
    if (fs == NULL) {
        errno = EINVAL;
        return -1;
    }
    if (fs->fd < 0) {
        errno = EBADF;
        return -1;
    }
    if (fs->read_only)
    {
        return 0;
    }
    if (fs->recovery_required) 
    {
        errno = EIO;
        return -1;
    }
    int result;
    do 
    {
        result = fsync(fs->fd);
    } 
    while (result == -1 && errno == EINTR);
    return result;
}

int fs_stat(const FsContext *fs, uint64_t file_id, FsInode *result)
{
    if (fs == NULL || result == NULL) 
    {
        errno = EINVAL;
        return -1;
    }
    size_t index;
    if (fs_find_inode(fs, file_id, &index) == -1)
    {
        return -1;
    }
    *result = fs->inodes[index].inode;
    return 0;
}
int fs_lookup_path(const FsContext *fs, const char *path, uint64_t *file_id)
{
    if (fs == NULL || path == NULL || file_id == NULL || path[0] != '/') 
    {
        errno = EINVAL;
        return -1;
    }
    if (fs->dir_entry_count > FS_MAX_DIR_ENTRIES) 
    {
        errno = EINVAL;
        return -1;
    }
    uint64_t current = 1;
    size_t index;
    if (fs_find_inode(fs, current, &index) == -1)
    {
        return -1;
    }
    if (fs->inodes[index].inode.type != FS_TYPE_DIRECTORY) 
    {
        errno = EIO;
        return -1;
    }
    const char *position = path + 1;
    while (*position != '\0') 
    {
        while (*position == '/')
        {
            position++;
        }
        if (fs_find_inode(fs, current, &index) == -1)
        {
            return -1;
        }
        if (fs->inodes[index].inode.type != FS_TYPE_DIRECTORY) 
        {
            errno = ENOTDIR;
            return -1;
        }
        if (*position == '\0')
        {
            break;
        }
        const char *name = position;
        while (*position != '\0' && *position != '/')
        {
            position++;
        }
        size_t length = (size_t)(position - name);
        if (length == 1 && name[0] == '.')
        {
            continue;
        }
        if (length == 2 && name[0] == '.' && name[1] == '.') 
        {
            if (current == 1)
            {
                continue;
            }
            uint64_t parent = 0;
            size_t matches = 0;
            for (size_t i = 0; i < fs->dir_entry_count; i++) 
            {
                if (fs->dir_entries[i].entry.target_id == current) 
                {
                    parent = fs->dir_entries[i].entry.parent_id;
                    matches++;
                }
            }
            if (matches != 1 || parent == 0 || parent == current) 
            {
                errno = EIO;
                return -1;
            }
            if (fs_find_inode(fs, parent, &index) == -1) 
            {
                errno = EIO;
                return -1;
            }
            if (fs->inodes[index].inode.type != FS_TYPE_DIRECTORY) 
            {
                errno = EIO;
                return -1;
            }
            current = parent;
            continue;
        }
        uint64_t child;
        if (fs_lookup_child(fs, current, name, length, &child) == -1)
        {
            return -1;
        }
        current = child;
    }
    *file_id = current;
    return 0;
}
int fs_readdir(const FsContext *fs, uint64_t directory_id, size_t *cursor, FsDirEntry *result)
{
    if (fs == NULL || cursor == NULL || result == NULL) 
    {
        errno = EINVAL;
        return -1;
    }
    if (fs->dir_entry_count > FS_MAX_DIR_ENTRIES || *cursor > fs->dir_entry_count) 
    {
        errno = EINVAL;
        return -1;
    }
    size_t index;
    if (fs_find_inode(fs, directory_id, &index) == -1)
    {
        return -1;
    }
    if (fs->inodes[index].inode.type != FS_TYPE_DIRECTORY) 
    {
        errno = ENOTDIR;
        return -1;
    }
    for (size_t i = *cursor; i < fs->dir_entry_count; i++) 
    {
        if (fs->dir_entries[i].entry.parent_id == directory_id) 
        {
            *result = fs->dir_entries[i].entry;
            *cursor = i + 1;
            return 1;
        }
    }
    *cursor = fs->dir_entry_count;
    return 0;
}