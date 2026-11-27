#include "../include/fs_format.h"
#include "../include/fs_store.h"
#include "../include/flash.h"
#include <stdint.h>
#include <errno.h>
#include <string.h>

uint32_t fs_get_u32_le (const unsigned char *source)
{
    uint32_t result = 0;
    for (int i=0; i<4; i++)
    {
        result = result | ((uint32_t)(source[i]) << 8*i);
    }
    return result;
}

void fs_put_u32_le (unsigned char *destination, uint32_t value)
{
    for (int i=0; i<4; i++)
    {
        destination[i] = (value >> 8*i)&0xFF;
    }
}

uint16_t fs_get_u16_le (const unsigned char *source)
{
    uint16_t result = 0;
    for (int i=0; i<2; i++)
    {
        result = result | ((uint16_t)(source[i]) << 8*i);
    }
    return result;
}

void fs_put_u16_le (unsigned char *destination, uint16_t value)
{
    for (int i=0; i<2; i++)
    {
        destination[i] = (value >> 8*i)&0xFF;
    }
}

uint64_t fs_get_u64_le (const unsigned char *source)
{
    uint64_t result = 0;
    for (int i=0; i<8; i++)
    {
        result = result | ((uint64_t)(source[i]) << 8*i);
    }
    return result;
}

void fs_put_u64_le (unsigned char *destination, uint64_t value)
{
    for (int i=0; i<8; i++)
    {
        destination[i] = (value >> 8*i)&0xFF;
    }
}

int fs_encode_superblock (const Superblock *sb, unsigned char *page)
{
    if(sb == NULL || page == NULL)
    {
        errno = EINVAL;
        return -1;
    }
    memset(page, 0xFF, FLASH_PAGE_SIZE);
    fs_put_u32_le(page, sb->magic);
    fs_put_u32_le(page+4, sb->format_version);
    fs_put_u32_le(page+8, sb->page_size);
    fs_put_u32_le(page+12, sb->pages_per_block);
    fs_put_u32_le(page+16, sb->block_count);
    fs_put_u32_le(page+20, sb->image_size);
    return 0;
}

int fs_decode_superblock (const unsigned char *page, Superblock *sb)
{
    if(sb == NULL || page == NULL)
    {
        errno = EINVAL;
        return -1;
    }
    Superblock local_sb;
    local_sb.magic = fs_get_u32_le(page);
    if (local_sb.magic != FS_MAGIC)
    {
        errno = EINVAL;
        return -1;
    }
    local_sb.format_version = fs_get_u32_le(page+4);
    if (local_sb.format_version != FORMAT_VERSION)
    {
        errno = EINVAL;
        return -1;
    }
    local_sb.page_size = fs_get_u32_le(page+8);
    if (local_sb.page_size != FLASH_PAGE_SIZE)
    {
        errno = EINVAL;
        return -1;
    }
    local_sb.pages_per_block = fs_get_u32_le(page+12);
    if (local_sb.pages_per_block != FLASH_PAGES_PER_BLOCK)
    {
        errno = EINVAL;
        return -1;
    }
    local_sb.block_count = fs_get_u32_le(page+16);
    if (local_sb.block_count != FLASH_BLOCK_COUNT)
    {
        errno = EINVAL;
        return -1;
    }
    local_sb.image_size = fs_get_u32_le(page+20);
    if (local_sb.image_size != FLASH_IMAGE_SIZE)
    {
        errno = EINVAL;
        return -1;
    }
    *sb = local_sb;
    return 0;
}

uint32_t fs_crc32 (const unsigned char *data, size_t length)
{
    uint32_t accumulator = 0xFFFFFFFF;
    for(size_t i=0; i<length; i++)
    {
        accumulator^=data[i];
        for(int j=0; j<8; j++)
        {
            if (accumulator & 1)
            {
                accumulator = (accumulator >> 1) ^ (0xEDB88320);
            }
            else
            {
                accumulator = (accumulator >> 1);
            }
        }
    }
    accumulator ^= 0xFFFFFFFF;
    return (accumulator);
}

static int fs_record_shape_valid(uint16_t kind, uint32_t length)
{
    switch (kind) {
        case RECORD_KIND_FILE_DATA:
            return length <= FS_PAYLOAD_SIZE;
        case RECORD_KIND_INODE:
            return length == INODE_ENCODED_SIZE;
        case RECORD_KIND_DIR_ENTRY:
            return length == FS_DIR_ENTRY_ENCODED_SIZE;
        case RECORD_KIND_COMMIT:
            return length == FS_COMMIT_ENCODED_SIZE;
        case RECORD_KIND_INDEX_NODE:
            return length == FS_INDEX_NODE_ENCODED_SIZE;
        case RECORD_KIND_INDEX_ROOT:
            return length == FS_INDEX_ROOT_ENCODED_SIZE;
        case RECORD_KIND_SNAPSHOT:
            return length == FS_SNAPSHOT_ENCODED_SIZE;
        default:
            return 0;
    }
}

int fs_encode_page_header (const PageHeader *header, unsigned char *destination)
{
    if(header == NULL || destination == NULL)
    {
        errno = EINVAL;
        return -1;
    }
    if (header->magic != PH_MAGIC || header->format_version != FORMAT_VERSION ||!fs_record_shape_valid(header->record_kind, header->payload_length)) {
        errno = EINVAL;
        return -1;
    }
    if (header->payload_length > FLASH_PAGE_SIZE || header->data_slot >= FLASH_PAGE_COUNT)
    {
        errno = EINVAL;
        return -1;
    }
    fs_put_u32_le(destination, header->magic);
    fs_put_u16_le(destination+4, header->format_version);
    fs_put_u16_le(destination+6, header->record_kind);
    fs_put_u64_le(destination+8, header->page_id);
    fs_put_u64_le(destination+16, header->data_slot);
    fs_put_u64_le(destination+24, header->file_id);
    fs_put_u64_le(destination+32, header->file_version);
    fs_put_u64_le(destination+40, header->transaction_id);
    fs_put_u32_le(destination+48, header->file_page_index);
    fs_put_u32_le(destination+52, header->payload_length);
    fs_put_u32_le(destination+56, header->payload_crc32);
    fs_put_u32_le(destination+60, fs_crc32(destination, 60));
    return 0;
}

int fs_decode_page_header (const unsigned char *source, PageHeader *header)
{
    if(source == NULL || header == NULL)
    {
        errno = EINVAL;
        return -1;
    }
    uint32_t storedCS = fs_get_u32_le(source+60);
    uint32_t calculatedCS = fs_crc32(source, 60);
    if(storedCS != calculatedCS)
    {
        errno = EBADMSG;
        return -1;
    }
    PageHeader local_ph;
    local_ph.magic = fs_get_u32_le(source);
    if (local_ph.magic != PH_MAGIC)
    {
        errno = EINVAL;
        return -1;
    }
    local_ph.format_version = fs_get_u16_le(source+4);
    if (local_ph.format_version != FORMAT_VERSION)
    {
        errno = EINVAL;
        return -1;
    }
    local_ph.record_kind = fs_get_u16_le(source+6);
    local_ph.page_id = fs_get_u64_le(source+8);
    local_ph.data_slot = fs_get_u64_le(source+16);
    if (local_ph.data_slot >= FLASH_PAGE_COUNT)
    {
        errno = EINVAL;
        return -1;
    }
    local_ph.file_id = fs_get_u64_le(source+24);
    local_ph.file_version = fs_get_u64_le(source+32);
    local_ph.transaction_id = fs_get_u64_le(source+40);
    local_ph.file_page_index = fs_get_u32_le(source+48);
    local_ph.payload_length = fs_get_u32_le(source+52);
    if (local_ph.payload_length > FLASH_PAGE_SIZE)
    {
        errno = EINVAL;
        return -1;
    }
    if (!fs_record_shape_valid(local_ph.record_kind, local_ph.payload_length)) {
        errno = EINVAL;
        return -1;
    }
    local_ph.payload_crc32 = fs_get_u32_le(source+56);
    local_ph.header_crc32 = fs_get_u32_le(source+60);
    *header = local_ph;
    return 0;
}

static int fs_inode_valid(const FsInode *inode)
{
    if (inode->file_id == 0 || inode->file_version == 0 ||
        (inode->type != FS_TYPE_REGULAR && inode->type != FS_TYPE_DIRECTORY) ||
        (inode->permissions & ~07777U) != 0) {
        errno = EINVAL;
        return -1;
    }
    return 0;
}
static int fs_dir_entry_valid(const FsDirEntry *entry)
{
    if (entry->parent_id == 0 || entry->target_id == 0 ||
        entry->name_length == 0 || entry->name_length > FS_NAME_MAX) {
        errno = EINVAL;
        return -1;
    }
    for (size_t i = 0; i < entry->name_length; i++) {
        if (entry->name[i] == '\0' || entry->name[i] == '/') {
            errno = EINVAL;
            return -1;
        }
    }
    if ((entry->name_length == 1 && entry->name[0] == '.') ||
        (entry->name_length == 2 && entry->name[0] == '.' &&
         entry->name[1] == '.')) {
        errno = EINVAL;
        return -1;
    }
    return 0;
}
int fs_encode_inode(const FsInode *inode, unsigned char *destination)
{
    if (inode == NULL || destination == NULL) {
        errno = EINVAL;
        return -1;
    }
    if (fs_inode_valid(inode) == -1)
        return -1;
    fs_put_u64_le(destination, inode->file_id);
    fs_put_u64_le(destination + 8, inode->file_version);
    fs_put_u64_le(destination + 16, inode->size);
    fs_put_u64_le(destination + 24, inode->atime);
    fs_put_u64_le(destination + 32, inode->mtime);
    fs_put_u64_le(destination + 40, inode->ctime);
    fs_put_u16_le(destination + 48, inode->type);
    fs_put_u16_le(destination + 50, inode->permissions);
    fs_put_u32_le(destination + 52, inode->uid);
    fs_put_u32_le(destination + 56, inode->gid);
    fs_put_u32_le(destination + 60, inode->link_count);
    return 0;
}
int fs_decode_inode(const unsigned char *source, FsInode *inode)
{
    if (source == NULL || inode == NULL) {
        errno = EINVAL;
        return -1;
    }
    FsInode temporary;
    temporary.file_id = fs_get_u64_le(source);
    temporary.file_version = fs_get_u64_le(source + 8);
    temporary.size = fs_get_u64_le(source + 16);
    temporary.atime = fs_get_u64_le(source + 24);
    temporary.mtime = fs_get_u64_le(source + 32);
    temporary.ctime = fs_get_u64_le(source + 40);
    temporary.type = fs_get_u16_le(source + 48);
    temporary.permissions = fs_get_u16_le(source + 50);
    temporary.uid = fs_get_u32_le(source + 52);
    temporary.gid = fs_get_u32_le(source + 56);
    temporary.link_count = fs_get_u32_le(source + 60);
    if (fs_inode_valid(&temporary) == -1)
        return -1;
    *inode = temporary;
    return 0;
}
int fs_encode_dir_entry(const FsDirEntry *entry, unsigned char *destination)
{
    if (entry == NULL || destination == NULL) {
        errno = EINVAL;
        return -1;
    }
    if (fs_dir_entry_valid(entry) == -1)
        return -1;
    fs_put_u64_le(destination, entry->parent_id);
    fs_put_u64_le(destination + 8, entry->target_id);
    fs_put_u32_le(destination + 16, entry->name_length);
    memset(destination + 20, 0, FS_NAME_MAX + 1);
    memcpy(destination + 20, entry->name, entry->name_length);
    return 0;
}
int fs_decode_dir_entry(const unsigned char *source, FsDirEntry *entry)
{
    if (source == NULL || entry == NULL) {
        errno = EINVAL;
        return -1;
    }
    FsDirEntry temporary = {0};
    temporary.parent_id = fs_get_u64_le(source);
    temporary.target_id = fs_get_u64_le(source + 8);
    temporary.name_length = fs_get_u32_le(source + 16);
    if (temporary.name_length == 0 || temporary.name_length > FS_NAME_MAX) {
        errno = EINVAL;
        return -1;
    }
    memcpy(temporary.name, source + 20, temporary.name_length);
    if (fs_dir_entry_valid(&temporary) == -1)
        return -1;
    *entry = temporary;
    return 0;
}

int fs_encode_watermark(unsigned char *page, uint64_t file_id,
                          uint64_t page_id, uint64_t transaction_id)
{
    if (page == NULL || file_id == 0 || page_id == 0 || transaction_id == 0) {
        errno = EINVAL;
        return -1;
    }
    unsigned char *p = page + SUPERBLOCK_ENCODED_SIZE;
    fs_put_u32_le(p, FS_WATERMARK_MAGIC);
    fs_put_u64_le(p + 4, file_id);
    fs_put_u64_le(p + 12, page_id);
    fs_put_u64_le(p + 20, transaction_id);
    fs_put_u32_le(p + 28, fs_crc32(p, 28));
    return 0;
}
int fs_decode_watermark(const unsigned char *page, uint64_t *file_id,
                          uint64_t *page_id, uint64_t *transaction_id)
{
    if (page == NULL || file_id == NULL || page_id == NULL ||
        transaction_id == NULL) {
        errno = EINVAL;
        return -1;
    }
    const unsigned char *p = page + SUPERBLOCK_ENCODED_SIZE;
    size_t i = 0;
    while (i < FS_WATERMARK_ENCODED_SIZE && p[i] == 0xFF)
        i++;
    if (i == FS_WATERMARK_ENCODED_SIZE) {
        *file_id = 0;
        *page_id = 0;
        *transaction_id = 0;
        return 0;
    }
    if (fs_get_u32_le(p) != FS_WATERMARK_MAGIC ||
        fs_get_u32_le(p + 28) != fs_crc32(p, 28)) {
        errno = EBADMSG;
        return -1;
    }
    uint64_t file = fs_get_u64_le(p + 4);
    uint64_t record = fs_get_u64_le(p + 12);
    uint64_t transaction = fs_get_u64_le(p + 20);
    if (file == 0 || record == 0 || transaction == 0) {
        errno = EINVAL;
        return -1;
    }
    *file_id = file;
    *page_id = record;
    *transaction_id = transaction;
    return 0;
}