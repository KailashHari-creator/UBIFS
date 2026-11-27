#include "../include/fs_core.h"
#include "../include/fs_store.h"
#include "../include/fs_index.h"

#include <errno.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>

int fs_raw_context_init_fresh(int, FsContext *, uint32_t, uint32_t, uint64_t);

int fs_raw_create_file(FsContext *, uint64_t, const char *, size_t, uint16_t, uint32_t, uint32_t, uint64_t, uint64_t *);

int fs_raw_mkdir(FsContext *, uint64_t, const char *, size_t, uint16_t, uint32_t, uint32_t, uint64_t, uint64_t *);

int fs_raw_write_file(FsContext *, uint64_t, uint64_t, const unsigned char *, size_t, uint64_t, size_t *);

static int commit_pending(FsContext *pending, const FsContext *previous,
                           uint64_t first, uint64_t transaction)
{
    if (fs_index_prepare(pending, previous, transaction) == -1)
        return -1;
    if (first == 0 || pending->next_page_id <= first ||
        pending->next_page_id == UINT64_MAX) {
        errno = EOVERFLOW;
        return -1;
    }
    unsigned char payload[FS_COMMIT_ENCODED_SIZE];
    fs_put_u64_le(payload, first);
    fs_put_u64_le(payload + 8, pending->next_page_id - first);
    PageHeader header = {0};
    header.magic = PH_MAGIC;
    header.format_version = FORMAT_VERSION;
    header.record_kind = RECORD_KIND_COMMIT;
    header.page_id = pending->next_page_id++;
    header.transaction_id = transaction;
    header.payload_length = FS_COMMIT_ENCODED_SIZE;
    if (fs_sync(pending) == -1)
        return -1;
    size_t slot;
    if (fs_append_record(pending->fd, &pending->allocator, &header,
                         payload, &slot) == -1)
        return -1;
    int result = fs_sync(pending);
    if (result == 0)
        pending->last_transaction_id = transaction;
    return result;
}

static int finish_pending(FsContext *fs, FsContext *pending, int result, uint64_t first, uint64_t transaction)
{
    if (result == 0)
        result = commit_pending(pending, fs, first, transaction);
    if (result == -1) {
        if (pending->next_page_id != fs->next_page_id ||
            pending->next_transaction_id != fs->next_transaction_id) {
            fs->allocator = pending->allocator;
            fs->next_file_id = pending->next_file_id;
            fs->next_page_id = pending->next_page_id;
            fs->next_transaction_id = pending->next_transaction_id;
            fs->recovery_required = 1;
        }
        return -1;
    }
    *fs = *pending;
    return 0;
}

static int writable(const FsContext *fs)
{
    if (fs == NULL) {
        errno = EINVAL;
        return -1;
    }
    if (fs->fd < 0) {
        errno = EBADF;
        return -1;
    }
    if (fs->recovery_required || fs->read_only)  
    {
        errno = EROFS;
        return -1;
    }
    return 0;
}

int fs_context_init_fresh(int fd, FsContext *fs, uint32_t uid, uint32_t gid, uint64_t now)
{
    if (fs == NULL) {
        errno = EINVAL;
        return -1;
    }
    FsContext pending;
    if (fs_raw_context_init_fresh(fd, &pending, uid, gid, now) == -1)
        return -1;
    if (commit_pending(&pending, NULL, 1, 1) == -1)
        return -1;
    *fs = pending;
    return 0;
}
static int create_object(FsContext *fs, uint64_t parent_id, const char *name, size_t length, uint16_t permissions, uint32_t uid, uint32_t gid, uint64_t now, uint64_t *created, int directory)
{
    if (created == NULL) {
        errno = EINVAL;
        return -1;
    }
    if (writable(fs) == -1)
        return -1;
    FsContext pending = *fs;
    uint64_t id = 0;
    int result;
    if (directory)
        result = fs_raw_mkdir(&pending, parent_id, name, length,
                              permissions, uid, gid, now, &id);
    else
        result = fs_raw_create_file(&pending, parent_id, name, length,
                                    permissions, uid, gid, now, &id);
    if (finish_pending(fs, &pending, result, fs->next_page_id,
                        fs->next_transaction_id) == -1)
        return -1;
    *created = id;
    return 0;
}
int fs_create_file(FsContext *fs, uint64_t parent_id, const char *name, size_t length, uint16_t permissions, uint32_t uid, uint32_t gid, uint64_t now, uint64_t *created)
{
    return create_object(fs, parent_id, name, length, permissions,
                          uid, gid, now, created, 0);
}
int fs_mkdir(FsContext *fs, uint64_t parent_id, const char *name,
             size_t length, uint16_t permissions, uint32_t uid,
             uint32_t gid, uint64_t now, uint64_t *created)
{
    return create_object(fs, parent_id, name, length, permissions,
                          uid, gid, now, created, 1);
}
int fs_write_file(FsContext *fs, uint64_t file_id, uint64_t offset,
                  const unsigned char *buffer, size_t length,
                  uint64_t now, size_t *written)
{
    if (written == NULL) {
        errno = EINVAL;
        return -1;
    }
    *written = 0;
    if (writable(fs) == -1)
        return -1;
    FsContext pending = *fs;
    size_t count = 0;
    int result = fs_raw_write_file(&pending, file_id, offset,
                                   buffer, length, now, &count);
    if (result == 0 && length == 0)
        return 0;
    if (finish_pending(fs, &pending, result, fs->next_page_id,
                        fs->next_transaction_id) == -1)
        return -1;
    *written = count;
    return 0;
}
typedef struct StoredRecord {
    PageHeader header;
    size_t slot;
    int valid;
} StoredRecord;
static int bad_image(void)
{
    errno = EIO;
    return -1;
}

static int snapshot_name_valid(const char *name, size_t length)
{
    if (length == 0 || length > FS_SNAPSHOT_NAME_MAX)
        return 0;
    if ((length == 1 && name[0] == '.') ||
        (length == 2 && name[0] == '.' && name[1] == '.'))
        return 0;
    for (size_t i = 0; i < length; i++)
        if (name[i] == '/' || name[i] == '\0')
            return 0;
    return 1;
}
static int replay_snapshot(FsContext *fs, size_t slot)
{
    unsigned char payload[FS_PAYLOAD_SIZE];
    PageHeader header;
    if (fs_load_data_record(fs->fd, slot, &header, payload) == -1)
        return -1;
    FsSnapshot snapshot = {0};
    snapshot.transaction_id = fs_get_u64_le(payload);
    snapshot.created_at = fs_get_u64_le(payload + 8);
    snapshot.name_length = fs_get_u32_le(payload + 16);
    if (header.file_id != 0 || header.file_version != 0 ||
        header.file_page_index != 0 || fs_get_u32_le(payload + 20) != 0 ||
        snapshot.transaction_id == 0 ||
        snapshot.transaction_id != fs->last_transaction_id ||
        snapshot.transaction_id >= header.transaction_id ||
        !snapshot_name_valid((const char *)payload + 24, snapshot.name_length))
        return bad_image();
    if (fs->snapshot_count >= FS_MAX_SNAPSHOTS)
        return bad_image();
    memcpy(snapshot.name, payload + 24, snapshot.name_length);
    for (size_t i = 0; i < fs->snapshot_count; i++)
        if (strcmp(fs->snapshots[i].name, snapshot.name) == 0)
            return bad_image();
    fs->snapshots[fs->snapshot_count++] = snapshot;
    return 0;
}

static int apply_transaction(FsContext *fs, const StoredRecord *records,
                              const size_t *members, size_t count)
{
    size_t root_slot = 0, roots = 0;
    unsigned char payload[FS_PAYLOAD_SIZE];
    PageHeader header;
    for (size_t i = 0; i < count; i++) {
        const StoredRecord *record = &records[members[i]];
        if (record->header.record_kind != RECORD_KIND_INODE)
            continue;
        if (fs_load_data_record(fs->fd, record->slot, &header, payload) == -1)
            return -1;
        FsInode inode;
        if (fs_decode_inode(payload, &inode) == -1)
            return -1;
        if (header.file_id != inode.file_id ||
            header.file_version != inode.file_version)
            return bad_image();
        size_t index = fs->inode_count;
        for (size_t j = 0; j < fs->inode_count; j++)
            if (fs->inodes[j].inode.file_id == inode.file_id) {
                index = j;
                break;
            }
        FsInode old = {0};
        if (index < fs->inode_count)
            old = fs->inodes[index].inode;
        else if (fs->inode_count == FS_MAX_INODES) {
            errno = ENOSPC;
            return -1;
        }
        if (old.file_version == UINT64_MAX ||
            inode.file_version != old.file_version + 1 ||
            (old.file_id != 0 && old.type != inode.type))
            return bad_image();
        if (inode.type == FS_TYPE_REGULAR) {
            uint64_t pages = inode.size == 0 ? 0 :
                             1 + (inode.size - 1) / FS_PAYLOAD_SIZE;
            if (pages > FS_MAX_DATA_ENTRIES - fs->data_entry_count)
                return bad_image();
            size_t base = fs->data_entry_count;
            for (size_t page = 0; page < (size_t)pages; page++) {
                const StoredRecord *data = NULL;
                for (size_t j = 0; j < count; j++) {
                    const StoredRecord *candidate = &records[members[j]];
                    if (candidate->header.record_kind == RECORD_KIND_FILE_DATA &&
                        candidate->header.file_id == inode.file_id &&
                        candidate->header.file_version == inode.file_version &&
                        candidate->header.file_page_index == page) {
                        if (data != NULL)
                            return bad_image();
                        data = candidate;
                    }
                }
                FsDataEntry entry = {0};
                if (data != NULL) {
                    entry.page_id = data->header.page_id;
                    entry.header_slot = data->slot;
                } else {
                    size_t previous;
                    if (old.file_id == 0 ||
                        fs_find_data_entry(fs, old.file_id, old.file_version,
                                            (uint32_t)page, &previous) == -1)
                        return bad_image();
                    entry = fs->data_entries[previous];
                }
                if (fs_load_data_record(fs->fd, entry.header_slot,
                                        &header, payload) == -1)
                    return -1;
                uint64_t start = (uint64_t)page * FS_PAYLOAD_SIZE;
                uint64_t needed = inode.size - start;
                if (needed > FS_PAYLOAD_SIZE)
                    needed = FS_PAYLOAD_SIZE;
                if (header.record_kind != RECORD_KIND_FILE_DATA ||
                    header.file_id != inode.file_id ||
                    header.file_page_index != page ||
                    header.page_id != entry.page_id ||
                    header.file_version == 0 ||
                    header.file_version > inode.file_version ||
                    header.payload_length < needed)
                    return bad_image();
                entry.file_id = inode.file_id;
                entry.file_version = inode.file_version;
                entry.file_page_index = (uint32_t)page;
                fs->data_entries[base + page] = entry;
            }
            fs->data_entry_count += (size_t)pages;
        }
        fs->inodes[index].inode = inode;
        fs->inodes[index].header_slot = record->slot;
        if (index == fs->inode_count)
            fs->inode_count++;
    }
    for (size_t i = 0; i < count; i++) {
        const StoredRecord *record = &records[members[i]];
        if (record->header.record_kind == RECORD_KIND_FILE_DATA) {
            size_t index;
            if (fs_find_inode(fs, record->header.file_id, &index) == -1 ||
                fs->inodes[index].inode.type != FS_TYPE_REGULAR ||
                fs->inodes[index].inode.file_version != record->header.file_version ||
                (uint64_t)record->header.file_page_index * FS_PAYLOAD_SIZE >=
                    fs->inodes[index].inode.size)
                return bad_image();
            continue;
        }
        if (record->header.record_kind == RECORD_KIND_INODE)
            continue;
        if (record->header.record_kind == RECORD_KIND_INDEX_NODE)
            continue;
        if (record->header.record_kind == RECORD_KIND_INDEX_ROOT) 
        {
            root_slot = record->slot;
            roots++;
            continue;
        }
        if (record->header.record_kind != RECORD_KIND_DIR_ENTRY) {
            if (record->header.record_kind != RECORD_KIND_SNAPSHOT)
                return bad_image();
            if (replay_snapshot(fs, record->slot) == -1)
                return -1;
            continue;
        }
        if (fs_load_data_record(fs->fd, record->slot, &header, payload) == -1)
            return -1;
        FsDirEntry entry;
        if (fs_decode_dir_entry(payload, &entry) == -1)
            return -1;
        size_t parent, target;
        if (header.file_id != entry.parent_id ||
            fs_find_inode(fs, entry.parent_id, &parent) == -1 ||
            fs_find_inode(fs, entry.target_id, &target) == -1 ||
            fs->inodes[parent].inode.type != FS_TYPE_DIRECTORY ||
            fs->inodes[parent].inode.file_version != header.file_version)
            return bad_image();
        size_t index = fs->dir_entry_count;
        for (size_t j = 0; j < fs->dir_entry_count; j++)
            if (fs->dir_entries[j].entry.parent_id == entry.parent_id &&
                fs->dir_entries[j].entry.name_length == entry.name_length &&
                memcmp(fs->dir_entries[j].entry.name, entry.name,
                        entry.name_length) == 0) {
                index = j;
                break;
            }
        if (index == FS_MAX_DIR_ENTRIES) {
            errno = ENOSPC;
            return -1;
        }
        fs->dir_entries[index].entry = entry;
        fs->dir_entries[index].header_slot = record->slot;
        if (index == fs->dir_entry_count)
            fs->dir_entry_count++;
    }
    if (roots != 1)
        return bad_image();
    return fs_index_accept_root(fs, root_slot);
}

static uint64_t after_id(uint64_t value)
{
    return value == UINT64_MAX ? UINT64_MAX : value + 1;
}

static int mount_view(int fd, FsContext *fs, uint64_t transaction, uint64_t file_id, uint64_t version)
{
    if (fs == NULL) {
        errno = EINVAL;
        return -1;
    }
    if (fd < 0) {
        errno = EBADF;
        return -1;
    }
    if (flash_validate_image(fd) == -1)
        return -1;
    unsigned char page[FLASH_PAGE_SIZE], payload[FS_PAYLOAD_SIZE];
    Superblock sb;
    if (flash_read_page(fd, 0, page) == -1 ||
        fs_decode_superblock(page, &sb) == -1)
        return -1;
    uint64_t watermark_file, watermark_page, watermark_transaction;
    if (fs_decode_watermark(page, &watermark_file, &watermark_page,
                            &watermark_transaction) == -1)
        return -1;
    FsContext pending = {0};
    pending.fd = fd;
    StoredRecord records[FLASH_PAGE_COUNT];
    size_t commits[FLASH_PAGE_COUNT], used = 0, committed = 0;
    uint64_t max_page = 0, max_transaction = 0, max_file = 1;
    for (size_t slot = 0; slot < FLASH_PAGE_COUNT; slot++)
        pending.allocator.state[slot] = FS_PAGE_UNAVAILABLE;
    for (size_t slot = FLASH_PAGES_PER_BLOCK;
         slot < FLASH_PAGE_COUNT - FLASH_PAGES_PER_BLOCK; slot++) {
        if (flash_read_page(fd, slot, page) == -1) {
            if (errno != EBADMSG)
                return -1;
            pending.allocator.state[slot] = FS_PAGE_USED;
            continue;
        }
        size_t byte = 0;
        while (byte < sizeof(page) && page[byte] == 0xFF)
            byte++;
        pending.allocator.state[slot] = byte == sizeof(page) ?
                                       FS_PAGE_FREE : FS_PAGE_USED;
        if (byte == sizeof(page))
            continue;
        PageHeader header;
        if (fs_decode_page_header(page, &header) == -1)
            continue;
        if (header.data_slot != slot || header.page_id == 0 ||
            header.transaction_id == 0)
            continue;
        if (header.page_id > max_page)
            max_page = header.page_id;
        if (header.transaction_id > max_transaction)
            max_transaction = header.transaction_id;
        if (header.file_id > max_file)
            max_file = header.file_id;
        int valid = fs_crc32(page + PAGE_HEADER_ENCODED_SIZE,
                              header.payload_length) == header.payload_crc32;
        records[used].header = header;
        records[used].slot = slot;
        records[used].valid = valid;
        if (valid && header.record_kind == RECORD_KIND_COMMIT) {
            size_t j = committed;
            while (j > 0 &&
                   records[commits[j - 1]].header.page_id > header.page_id) {
                commits[j] = commits[j - 1];
                j--;
            }
            commits[j] = used;
            committed++;
        }
        used++;
    }
    uint64_t previous_page = 0, previous_transaction = 0;
    int found = 0;
    for (size_t c = 0; c < committed; c++) {
        const StoredRecord *commit = &records[commits[c]];
        PageHeader header;
        if (fs_load_data_record(fd, commit->slot, &header, payload) == -1)
            return -1;
        if (transaction != 0 && header.transaction_id > transaction)
            break;
        uint64_t first = fs_get_u64_le(payload);
        uint64_t count = fs_get_u64_le(payload + 8);
        if (first == 0 || count == 0 || count > FLASH_PAGE_COUNT ||
            first > UINT64_MAX - count ||
            first + count != header.page_id || first <= previous_page ||
            header.transaction_id <= previous_transaction)
            return bad_image();
        size_t members[FLASH_PAGE_COUNT];
        for (size_t i = 0; i < (size_t)count; i++) {
            size_t matches = 0;
            for (size_t j = 0; j < used; j++)
                if (records[j].header.page_id == first + i) {
                    if (!records[j].valid ||
                        records[j].header.transaction_id != header.transaction_id ||
                        records[j].header.record_kind == RECORD_KIND_COMMIT)
                        return bad_image();
                    members[i] = j;
                    matches++;
                }
            if (matches != 1)
                return bad_image();
        }
        if (apply_transaction(&pending, records, members, (size_t)count) == -1)
            return -1;
        previous_page = header.page_id;
        previous_transaction = header.transaction_id;
        pending.last_transaction_id = header.transaction_id;
        size_t version_index;
        if ((transaction != 0 && header.transaction_id == transaction) ||
            (file_id != 0 &&
             fs_find_inode(&pending, file_id, &version_index) == 0 &&
             pending.inodes[version_index].inode.file_version == version)) {
            found = 1;
            break;
        }
    }
    if ((transaction != 0 || file_id != 0) && !found) {
        errno = ENOENT;
        return -1;
    }
    size_t root;
    if (fs_find_inode(&pending, 1, &root) == -1 ||
        pending.inodes[root].inode.type != FS_TYPE_DIRECTORY)
        return bad_image();
    pending.next_page_id = after_id(max_page);
    pending.next_transaction_id = after_id(max_transaction);
    pending.next_file_id = after_id(max_file);
    if (watermark_file > pending.next_file_id)
    pending.next_file_id = watermark_file;
    if (watermark_page > pending.next_page_id)
        pending.next_page_id = watermark_page;
    if (watermark_transaction > pending.next_transaction_id)
        pending.next_transaction_id = watermark_transaction;
    pending.allocator.next_hint = FLASH_PAGES_PER_BLOCK;
    pending.read_only = transaction != 0 || file_id != 0;
    *fs = pending;
    return 0;
}

int fs_truncate_file(FsContext *fs, uint64_t file_id, uint64_t size, uint64_t now)
{
    if (writable(fs) == -1)
        return -1;
    size_t index;
    if (fs_find_inode(fs, file_id, &index) == -1)
        return -1;
    FsInode inode = fs->inodes[index].inode;
    if (inode.type == FS_TYPE_DIRECTORY) {
        errno = EISDIR;
        return -1;
    }
    if (inode.type != FS_TYPE_REGULAR) {
        errno = EINVAL;
        return -1;
    }
    if (size == inode.size)
        return 0;
    if (size > inode.size) {
        unsigned char zero = 0;
        size_t written;
        return fs_write_file(fs, file_id, size - 1, &zero, 1, now, &written);
    }
    if (fs->data_entry_count > FS_MAX_DATA_ENTRIES) {
        errno = EINVAL;
        return -1;
    }
    uint64_t pages = size == 0 ? 0 : 1 + (size - 1) / FS_PAYLOAD_SIZE;
    if (pages > FS_MAX_DATA_ENTRIES - fs->data_entry_count) {
        errno = ENOSPC;
        return -1;
    }
    if (inode.file_version == 0 || inode.file_version == UINT64_MAX ||
        fs->next_page_id == 0 || fs->next_page_id > UINT64_MAX - 2 ||
        fs->next_transaction_id == 0 || fs->next_transaction_id == UINT64_MAX) {
        errno = EOVERFLOW;
        return -1;
    }
    size_t available = 0;
    for (size_t i = FLASH_PAGES_PER_BLOCK;
         i < FLASH_PAGE_COUNT - FLASH_PAGES_PER_BLOCK; i++)
        if (fs->allocator.state[i] == FS_PAGE_FREE)
            available++;
    if (available < 2) {
        errno = ENOSPC;
        return -1;
    }
    FsContext pending = *fs;
    unsigned char payload[FS_PAYLOAD_SIZE];
    for (size_t i = 0; i < (size_t)pages; i++) {
        size_t old_index, count;
        uint64_t start = (uint64_t)i * FS_PAYLOAD_SIZE;
        size_t needed = (size_t)(size - start);
        if (needed > FS_PAYLOAD_SIZE)
            needed = FS_PAYLOAD_SIZE;
        if (fs_read_file(fs, file_id, start, payload, needed, &count) == -1)
            return -1;
        if (count != needed) {
            errno = EIO;
            return -1;
        }
        if (fs_find_data_entry(fs, file_id, inode.file_version,
                               (uint32_t)i, &old_index) == -1)
            return -1;
        FsDataEntry entry = fs->data_entries[old_index];
        entry.file_version = inode.file_version + 1;
        pending.data_entries[pending.data_entry_count++] = entry;
    }
    inode.file_version++;
    inode.size = size;
    inode.mtime = now;
    inode.ctime = now;
    if (fs_encode_inode(&inode, payload) == -1)
        return -1;
    PageHeader header = {0};
    header.magic = PH_MAGIC;
    header.format_version = FORMAT_VERSION;
    header.record_kind = RECORD_KIND_INODE;
    header.page_id = pending.next_page_id++;
    header.transaction_id = pending.next_transaction_id++;
    header.file_id = file_id;
    header.file_version = inode.file_version;
    header.payload_length = INODE_ENCODED_SIZE;
    size_t slot;
    int result = fs_append_record(pending.fd, &pending.allocator,
                                  &header, payload, &slot);
    if (result == 0) {
        pending.inodes[index].inode = inode;
        pending.inodes[index].header_slot = slot;
    }
    return finish_pending(fs, &pending, result, fs->next_page_id,
                           fs->next_transaction_id);
}

int fs_mount(int fd, FsContext *fs)
{
    return mount_view(fd, fs, 0, 0, 0);
}
int fs_open_version(int fd, uint64_t file_id, uint64_t version, FsContext *view)
{
    if (file_id == 0 || version == 0) {
        errno = EINVAL;
        return -1;
    }
    return mount_view(fd, view, 0, file_id, version);
}
int fs_open_snapshot(int fd, const char *name, FsContext *view)
{
    if (name == NULL || view == NULL ||
        !snapshot_name_valid(name, strlen(name))) {
        errno = EINVAL;
        return -1;
    }
    FsContext latest;
    if (fs_mount(fd, &latest) == -1)
        return -1;
    for (size_t i = 0; i < latest.snapshot_count; i++)
        if (strcmp(latest.snapshots[i].name, name) == 0)
            return mount_view(fd, view, latest.snapshots[i].transaction_id, 0, 0);
    errno = ENOENT;
    return -1;
}
int fs_snapshot_create(FsContext *fs, const char *name, uint64_t now)
{
    if (name == NULL || !snapshot_name_valid(name, strlen(name))) {
        errno = EINVAL;
        return -1;
    }
    if (writable(fs) == -1)
        return -1;
    if (fs->snapshot_count > FS_MAX_SNAPSHOTS) {
        errno = EINVAL;
        return -1;
    }
    for (size_t i = 0; i < fs->snapshot_count; i++)
        if (strcmp(fs->snapshots[i].name, name) == 0) {
            errno = EEXIST;
            return -1;
        }
    if (fs->snapshot_count == FS_MAX_SNAPSHOTS) {
        errno = ENOSPC;
        return -1;
    }
    if (fs->last_transaction_id == 0 || fs->next_transaction_id == 0 ||
        fs->next_transaction_id == UINT64_MAX || fs->next_page_id == 0 ||
        fs->next_page_id > UINT64_MAX - 3) {
        errno = EOVERFLOW;
        return -1;
    }
    size_t available = 0;
    for (size_t i = FLASH_PAGES_PER_BLOCK;
         i < FLASH_PAGE_COUNT - FLASH_PAGES_PER_BLOCK; i++)
        if (fs->allocator.state[i] == FS_PAGE_FREE)
            available++;
    if (available < 3) {
        errno = ENOSPC;
        return -1;
    }
    FsContext pending = *fs;
    FsSnapshot snapshot = {0};
    snapshot.transaction_id = fs->last_transaction_id;
    snapshot.created_at = now;
    snapshot.name_length = (uint32_t)strlen(name);
    memcpy(snapshot.name, name, snapshot.name_length);
    unsigned char payload[FS_SNAPSHOT_ENCODED_SIZE] = {0};
    fs_put_u64_le(payload, snapshot.transaction_id);
    fs_put_u64_le(payload + 8, now);
    fs_put_u32_le(payload + 16, snapshot.name_length);
    memcpy(payload + 24, name, snapshot.name_length);
    PageHeader header = {0};
    header.magic = PH_MAGIC;
    header.format_version = FORMAT_VERSION;
    header.record_kind = RECORD_KIND_SNAPSHOT;
    header.page_id = pending.next_page_id++;
    header.transaction_id = pending.next_transaction_id++;
    header.payload_length = sizeof(payload);
    size_t slot;
    int result = fs_append_record(pending.fd, &pending.allocator,
                                  &header, payload, &slot);
    if (result == 0)
        pending.snapshots[pending.snapshot_count++] = snapshot;
    return finish_pending(fs, &pending, result, fs->next_page_id,
                           fs->next_transaction_id);
}
