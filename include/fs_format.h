#ifndef UBIFS_FS_FORMAT_S
#define UBIFS_FS_FORMAT_S

#include <stdint.h>
#include <stddef.h>
#include "../include/fs_alloc.h"
#include "../include/fs_format.h"
#include "../include/flash.h"

#define FS_PAYLOAD_SIZE (FLASH_PAGE_SIZE - PAGE_HEADER_ENCODED_SIZE)
#define FS_MAGIC 0x04052006
#define FORMAT_VERSION 4
#define RECORD_KIND_INDEX_NODE 0x060B
#define RECORD_KIND_INDEX_ROOT 0x060C
#define FS_INDEX_NODE_ENCODED_SIZE 144
#define FS_INDEX_ROOT_ENCODED_SIZE 24
#define RECORD_KIND_COMMIT 0x060A
#define FS_COMMIT_ENCODED_SIZE 16
#define SUPERBLOCK_ENCODED_SIZE 24
#define PAGE_HEADER_ENCODED_SIZE 64
#define INODE_ENCODED_SIZE 64
#define PH_MAGIC 0x01020304
#define RECORD_KIND_FILE_DATA 0x0607
#define FS_TYPE_REGULAR 1
#define FS_TYPE_DIRECTORY 2
#define FS_DIR_ENTRY_ENCODED_SIZE 276
#define FS_NAME_MAX 255
#define RECORD_KIND_INODE 0x0608
#define RECORD_KIND_DIR_ENTRY 0x0609
#define RECORD_KIND_SNAPSHOT 0x060D
#define FS_SNAPSHOT_ENCODED_SIZE 88
#define FS_WATERMARK_MAGIC 0x574D3031
#define FS_WATERMARK_ENCODED_SIZE 32

typedef struct Superblock 
{
    uint32_t magic;
    uint32_t format_version;
    uint32_t page_size;
    uint32_t pages_per_block;
    uint32_t block_count;
    uint32_t image_size;
} Superblock;

typedef struct PageHeader
{
    uint32_t magic;
    uint16_t format_version;
    uint16_t record_kind;
    uint64_t page_id;
    uint64_t data_slot;
    uint64_t file_id;
    uint64_t file_version;
    uint64_t transaction_id;
    uint32_t file_page_index;
    uint32_t payload_length;
    uint32_t payload_crc32;
    uint32_t header_crc32;
} PageHeader;

typedef struct FsInode
{
    uint64_t file_id;
    uint64_t file_version;
    uint64_t size;
    uint64_t atime;
    uint64_t mtime;
    uint64_t ctime;
    uint64_t type;
    uint64_t permissions;
    uint64_t uid;
    uint64_t gid;
    uint64_t link_count;
} FsInode;

typedef struct FsDirEntry
{
    uint64_t parent_id;
    uint64_t target_id;
    uint32_t name_length;
    char name[256]; 
} FsDirEntry;

/**
 * @brief Helper function to convert four bytes in little-endian into a 32-bit number
 * 
 * @param[in] source Pointer to the array of bytes
 * 
 * @return a 32-bit number structured as a little-endian represented number
 */
uint32_t fs_get_u32_le (const unsigned char *source);

/**
 * @brief Helper function to convert a 32-bit number into four bytes in little-endian
 * 
 * @param[out] destination Pointer to the array that will contain the four bytes
 * @param[in] value The 32-bit number that is to be broken down
 */
void fs_put_u32_le (unsigned char *destination, uint32_t value);

/**
 * @brief Helper function to convert two bytes in little-endian into a 16-bit number
 * 
 * @param[in] source Pointer to the array of bytes
 * 
 * @return a 16-bit number structured as a little-endian represented number
 */
uint16_t fs_get_u16_le (const unsigned char *source);

/**
 * @brief Helper function to convert a 16-bit number into two bytes in little-endian
 * 
 * @param[out] destination Pointer to the array that will contain the two bytes
 * @param[in] value The 16-bit number that is to be broken down
 */
void fs_put_u16_le (unsigned char *destination, uint16_t value);

/**
 * @brief Helper function to convert eight bytes in little-endian into a 64-bit number
 * 
 * @param[in] source Pointer to the array of bytes
 * 
 * @return a 64-bit number structured as a little-endian represented number
 */
uint64_t fs_get_u64_le (const unsigned char *source);

/**
 * @brief Helper function to convert a 64-bit number into eight bytes in little-endian
 * 
 * @param[out] destination Pointer to the array that will contain the eight bytes
 * @param[in] value The 64-bit number that is to be broken down
 */
void fs_put_u64_le (unsigned char *destination, uint64_t value);

/**
 * @brief Encodes a superblock structure into a flash page
 *
 * @param[in] sb Pointer to the superblock structure to encode
 * @param[out] page Pointer to the buffer that will contain the encoded superblock
 *
 * @return 0 on success, or -1 if an error occurs and errno is set
 */
int fs_encode_superblock (const Superblock *sb, unsigned char *page);

/**
 * @brief Decodes and validates a superblock from a flash page
 *
 * @param[in] page Pointer to the buffer containing the encoded superblock
 * @param[out] sb Pointer to the superblock structure that will receive the decoded values
 *
 * @return 0 on success, or -1 if an error occurs and errno is set
 */
int fs_decode_superblock (const unsigned char *page, Superblock *sb);

/**
 * @brief Calculates the CRC32 checksum for a block of data
 *
 * @param[in] data Pointer to the data block
 * @param[in] length Number of bytes in the data block
 *
 * @return The calculated CRC32 checksum
 */
uint32_t fs_crc32 (const unsigned char *data, size_t length);

/**
 * @brief Encodes a page header structure into a destination buffer
 *
 * @param[in] header Pointer to the page header structure to encode
 * @param[out] destination Pointer to the buffer that will contain the encoded page header
 *
 * @return 0 on success, or -1 if an error occurs and errno is set
 */
int fs_encode_page_header (const PageHeader *header, unsigned char *destination);

/**
 * @brief Decodes and validates a page header from a source buffer
 *
 * @param[in] source Pointer to the buffer containing the encoded page header
 * @param[out] header Pointer to the page header structure that will receive the decoded values
 *
 * @return 0 on success, or -1 if an error occurs and errno is set
 */
int fs_decode_page_header (const unsigned char *source, PageHeader *header);

int fs_encode_inode(const FsInode *inode, unsigned char *destination);

int fs_decode_inode(const unsigned char *source, FsInode *inode);

int fs_encode_dir_entry(const FsDirEntry *entry, unsigned char *destination);

int fs_decode_dir_entry(const unsigned char *source, FsDirEntry *entry);

int fs_append_record(int fd, FsAllocator *allocator, const PageHeader *header, const unsigned char *payload, size_t *stored_header_slot);

int fs_encode_watermark(unsigned char *page, uint64_t file_id, uint64_t page_id, uint64_t transaction_id);

int fs_decode_watermark(const unsigned char *page, uint64_t *file_id, uint64_t *page_id, uint64_t *transaction_id);

#endif