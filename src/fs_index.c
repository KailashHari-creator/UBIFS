#include "../include/fs_index.h"
#include "../include/fs_store.h"

#include <errno.h>
#include <inttypes.h>
#include <string.h>

#define FANOUT 4
#define MAX_LEVEL 8
typedef struct IndexEntry 
{
    uint64_t file_id;
    uint32_t page_index;
    uint64_t slot;
    uint64_t page_id;
} IndexEntry;
typedef struct IndexNode 
{
    uint32_t level, count;
    IndexEntry entries[FANOUT];
    uint64_t slot, page_id;
} IndexNode;
static int corrupt(void)
{
    errno = EIO;
    return -1;
}

static int compare(const IndexEntry *a, const IndexEntry *b)
{
    if (a->file_id != b->file_id)
        return a->file_id < b->file_id ? -1 : 1;
    return (a->page_index > b->page_index) - (a->page_index < b->page_index);
}

static int usable(uint64_t slot)
{
    return slot >= FLASH_PAGES_PER_BLOCK &&
           slot < FLASH_PAGE_COUNT - FLASH_PAGES_PER_BLOCK;
}

static int read_node(int fd, uint64_t slot, uint64_t id, uint32_t level, IndexNode *node)
{
    if (!usable(slot) || id == 0 || level >= MAX_LEVEL)
        return corrupt();
    unsigned char payload[FS_PAYLOAD_SIZE];
    PageHeader header;
    if (fs_load_data_record(fd, (size_t)slot, &header, payload) == -1)
        return -1;
    if (header.record_kind != RECORD_KIND_INDEX_NODE ||
        header.page_id != id || header.file_id != 0 ||
        header.file_version != 0 || header.file_page_index != 0)
        return corrupt();
    *node = (IndexNode){0};
    node->level = fs_get_u32_le(payload);
    node->count = fs_get_u32_le(payload + 4);
    node->slot = slot;
    node->page_id = id;
    if (node->level != level || node->count == 0 || node->count > FANOUT ||
        fs_get_u64_le(payload + 8) != 0)
        return corrupt();
    for (size_t i = 0; i < node->count; i++) {
        const unsigned char *p = payload + 16 + i * 32;
        IndexEntry *entry = &node->entries[i];
        entry->file_id = fs_get_u64_le(p);
        entry->page_index = fs_get_u32_le(p + 8);
        entry->slot = fs_get_u64_le(p + 16);
        entry->page_id = fs_get_u64_le(p + 24);
        if (fs_get_u32_le(p + 12) != 0 || entry->file_id == 0 ||
            !usable(entry->slot) || entry->page_id == 0 ||
            entry->page_id >= id ||
            (i != 0 && compare(&node->entries[i - 1], entry) >= 0))
            return corrupt();
    }
    return 0;
}

static int collect_tree(int fd, uint64_t slot, uint64_t id, uint32_t level, IndexNode *cache, size_t *count, IndexEntry *minimum)
{
    if (*count >= FLASH_PAGE_COUNT)
        return corrupt();
    size_t index = (*count)++;
    if (read_node(fd, slot, id, level, &cache[index]) == -1)
        return -1;
    IndexNode *node = &cache[index];
    *minimum = node->entries[0];
    if (level == 0)
        return 0;
    for (size_t i = 0; i < node->count; i++) {
        IndexEntry child_minimum;
        size_t child_index = *count;
        IndexEntry entry = node->entries[i];
        if (collect_tree(fd, entry.slot, entry.page_id, level - 1,
                          cache, count, &child_minimum) == -1)
            return -1;
        IndexNode *child = &cache[child_index];
        if (compare(&child->entries[child->count - 1], &entry) != 0 ||
            (i != 0 && compare(&node->entries[i - 1], &child_minimum) >= 0))
            return corrupt();
        if (i == 0)
            *minimum = child_minimum;
    }
    return 0;
}

static int append_record(FsContext *fs, uint16_t kind, const unsigned char *payload, uint32_t length, uint64_t transaction, size_t *slot, uint64_t *id)
{
    if (fs->next_page_id == 0 || fs->next_page_id == UINT64_MAX) {
        errno = EOVERFLOW;
        return -1;
    }
    PageHeader header = {0};
    header.magic = PH_MAGIC;
    header.format_version = FORMAT_VERSION;
    header.record_kind = kind;
    header.page_id = fs->next_page_id++;
    header.transaction_id = transaction;
    header.payload_length = length;
    *id = header.page_id;
    return fs_append_record(fs->fd, &fs->allocator, &header, payload, slot);
}

static int same_node(const IndexNode *a, const IndexNode *b)
{
    if (a->level != b->level || a->count != b->count)
        return 0;
    for (size_t i = 0; i < a->count; i++)
        if (compare(&a->entries[i], &b->entries[i]) != 0 ||
            a->entries[i].slot != b->entries[i].slot ||
            a->entries[i].page_id != b->entries[i].page_id)
            return 0;
    return 1;
}

static int store_node(FsContext *fs, const IndexNode *node, const IndexNode *cache, size_t cached, uint64_t transaction, IndexEntry *reference)
{
    *reference = node->entries[node->count - 1];
    for (size_t i = 0; i < cached; i++)
        if (same_node(node, &cache[i])) {
            reference->slot = cache[i].slot;
            reference->page_id = cache[i].page_id;
            return 0;
        }
    unsigned char payload[FS_INDEX_NODE_ENCODED_SIZE] = {0};
    fs_put_u32_le(payload, node->level);
    fs_put_u32_le(payload + 4, node->count);
    for (size_t i = 0; i < node->count; i++) {
        unsigned char *p = payload + 16 + i * 32;
        fs_put_u64_le(p, node->entries[i].file_id);
        fs_put_u32_le(p + 8, node->entries[i].page_index);
        fs_put_u64_le(p + 16, node->entries[i].slot);
        fs_put_u64_le(p + 24, node->entries[i].page_id);
    }
    size_t slot;
    uint64_t id;
    if (append_record(fs, RECORD_KIND_INDEX_NODE, payload, sizeof(payload),
                       transaction, &slot, &id) == -1)
        return -1;
    reference->slot = slot;
    reference->page_id = id;
    return 0;
}

int fs_index_lookup(const FsContext *fs, uint64_t file_id, uint32_t page_index, FsDataEntry *result)
{
    if (fs == NULL || result == NULL || file_id == 0) {
        errno = EINVAL;
        return -1;
    }
    if (fs->index_page_id == 0) {
        errno = ENOENT;
        return -1;
    }
    IndexEntry key = {.file_id = file_id, .page_index = page_index};
    uint64_t slot = fs->index_slot, id = fs->index_page_id;
    uint32_t level = fs->index_level;
    for (;;) {
        IndexNode node;
        if (read_node(fs->fd, slot, id, level, &node) == -1)
            return -1;
        size_t i = 0;
        while (i < node.count && compare(&node.entries[i], &key) < 0)
            i++;
        if (i == node.count ||
            (level == 0 && compare(&node.entries[i], &key) != 0)) {
            errno = ENOENT;
            return -1;
        }
        IndexEntry entry = node.entries[i];
        if (level == 0) {
            *result = (FsDataEntry){
                .file_id = file_id,
                .file_page_index = page_index,
                .page_id = entry.page_id,
                .header_slot = (size_t)entry.slot
            };
            return 0;
        }
        slot = entry.slot;
        id = entry.page_id;
        level--;
    }
}

int fs_index_prepare(FsContext *fs, const FsContext *previous, uint64_t transaction)
{
    IndexNode cache[FLASH_PAGE_COUNT];
    size_t cached = 0;
    IndexEntry minimum;
    if (previous != NULL && previous->index_page_id != 0 &&
        collect_tree(fs->fd, previous->index_slot, previous->index_page_id,
                      previous->index_level, cache, &cached, &minimum) == -1)
        return -1;
    IndexEntry entries[FS_MAX_DATA_ENTRIES], next[FS_MAX_DATA_ENTRIES];
    size_t count = 0;
    for (size_t i = 0; i < fs->inode_count; i++) {
        const FsInode *inode = &fs->inodes[i].inode;
        if (inode->type != FS_TYPE_REGULAR)
            continue;
        uint64_t pages = inode->size == 0 ? 0 :
                         1 + (inode->size - 1) / FS_PAYLOAD_SIZE;
        if (pages > FS_MAX_DATA_ENTRIES - count) {
            errno = ENOSPC;
            return -1;
        }
        for (size_t page = 0; page < (size_t)pages; page++) {
            size_t index;
            if (fs_find_data_entry(fs, inode->file_id, inode->file_version,
                                   (uint32_t)page, &index) == -1)
                return -1;
            const FsDataEntry *data = &fs->data_entries[index];
            entries[count++] = (IndexEntry){
                .file_id = inode->file_id, .page_index = (uint32_t)page,
                .slot = data->header_slot, .page_id = data->page_id
            };
        }
    }
    for (size_t i = 1; i < count; i++) {
        IndexEntry entry = entries[i];
        size_t j = i;
        while (j > 0 && compare(&entries[j - 1], &entry) > 0) {
            entries[j] = entries[j - 1];
            j--;
        }
        entries[j] = entry;
    }
    fs->index_slot = 0;
    fs->index_page_id = 0;
    fs->index_level = 0;
    uint32_t level = 0;
    while (count != 0) {
        if (level >= MAX_LEVEL)
            return corrupt();
        size_t groups = (count + FANOUT - 1) / FANOUT;
        size_t base = count / groups, extra = count % groups, start = 0;
        for (size_t group = 0; group < groups; group++) {
            IndexNode node = {0};
            node.level = level;
            node.count = (uint32_t)(base + (group < extra));
            for (size_t i = 0; i < node.count; i++)
                node.entries[i] = entries[start++];
            if (store_node(fs, &node, cache, cached, transaction,
                            &next[group]) == -1)
                return -1;
        }
        if (groups == 1) {
            fs->index_slot = next[0].slot;
            fs->index_page_id = next[0].page_id;
            fs->index_level = level;
            break;
        }
        memcpy(entries, next, groups * sizeof(entries[0]));
        count = groups;
        level++;
    }
    unsigned char payload[FS_INDEX_ROOT_ENCODED_SIZE] = {0};
    fs_put_u64_le(payload, fs->index_slot);
    fs_put_u64_le(payload + 8, fs->index_page_id);
    fs_put_u32_le(payload + 16, fs->index_level);
    size_t slot;
    uint64_t id;
    return append_record(fs, RECORD_KIND_INDEX_ROOT, payload, sizeof(payload),
                          transaction, &slot, &id);
}

int fs_index_accept_root(FsContext *fs, size_t record_slot)
{
    unsigned char payload[FS_PAYLOAD_SIZE];
    PageHeader header;
    if (fs_load_data_record(fs->fd, record_slot, &header, payload) == -1)
        return -1;
    if (header.record_kind != RECORD_KIND_INDEX_ROOT ||
        header.file_id != 0 || header.file_version != 0 ||
        header.file_page_index != 0 || fs_get_u32_le(payload + 20) != 0)
        return corrupt();
    fs->index_slot = fs_get_u64_le(payload);
    fs->index_page_id = fs_get_u64_le(payload + 8);
    fs->index_level = fs_get_u32_le(payload + 16);
    IndexNode cache[FLASH_PAGE_COUNT];
    size_t cached = 0, leaves = 0, expected = 0;
    IndexEntry minimum;
    if (fs->index_page_id == 0) {
        if (fs->index_slot != 0 || fs->index_level != 0)
            return corrupt();
    } else {
        if (fs->index_page_id >= header.page_id ||
            collect_tree(fs->fd, fs->index_slot, fs->index_page_id,
                          fs->index_level, cache, &cached, &minimum) == -1)
            return corrupt();
        for (size_t i = 0; i < cached; i++)
            if (cache[i].level == 0)
                leaves += cache[i].count;
    }
    for (size_t i = 0; i < fs->inode_count; i++) {
        const FsInode *inode = &fs->inodes[i].inode;
        if (inode->type != FS_TYPE_REGULAR)
            continue;
        uint64_t pages = inode->size == 0 ? 0 :
                         1 + (inode->size - 1) / FS_PAYLOAD_SIZE;
        if (pages > FS_MAX_DATA_ENTRIES - expected)
            return corrupt();
        expected += (size_t)pages;
        for (size_t page = 0; page < (size_t)pages; page++) {
            FsDataEntry found;
            size_t index;
            if (fs_index_lookup(fs, inode->file_id, (uint32_t)page, &found) == -1 ||
                fs_find_data_entry(fs, inode->file_id, inode->file_version,
                                   (uint32_t)page, &index) == -1 ||
                found.header_slot != fs->data_entries[index].header_slot ||
                found.page_id != fs->data_entries[index].page_id)
                return corrupt();
        }
    }
    return leaves == expected ? 0 : corrupt();
}

int fs_index_dump(const FsContext *fs, FILE *output)
{
    if (fs == NULL || output == NULL) {
        errno = EINVAL;
        return -1;
    }
    fprintf(output, "Root: slot=%" PRIu64 " id=%" PRIu64 " level=%u\n",
            fs->index_slot, fs->index_page_id, fs->index_level);
    if (fs->index_page_id == 0)
        return 0;
    IndexNode cache[FLASH_PAGE_COUNT];
    size_t count = 0;
    IndexEntry minimum;
    if (collect_tree(fs->fd, fs->index_slot, fs->index_page_id,
                      fs->index_level, cache, &count, &minimum) == -1)
        return -1;
    for (size_t i = 0; i < count; i++) {
        IndexNode *node = &cache[i];
        fprintf(output, "%s level=%u slot=%" PRIu64 " id=%" PRIu64 "\n",
                node->level == 0 ? "Leaf" : "Internal",
                node->level, node->slot, node->page_id);
        for (size_t j = 0; j < node->count; j++)
            fprintf(output, "  file=%" PRIu64 " page=%u -> slot=%" PRIu64
                    " id=%" PRIu64 "\n", node->entries[j].file_id,
                    node->entries[j].page_index, node->entries[j].slot,
                    node->entries[j].page_id);
    }
    return ferror(output) ? corrupt() : 0;
}