#include "../include/fs_core.h"
#include "../include/fs_store.h"
#include "../include/fs_format.h"
#include "../include/flash.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#define CHECK(condition, message) \
    do { \
        if (!(condition)) { \
            fprintf(stderr, "FAIL: %s\n", message); \
            goto cleanup; \
        } \
    } while (0)
static int verify_inode(int fd, size_t slot, const FsInode *expected,
                        uint64_t *transaction_id)
{
    unsigned char payload[FS_PAYLOAD_SIZE];
    unsigned char encoded[INODE_ENCODED_SIZE];
    PageHeader header;
    if (fs_load_data_record(fd, slot, &header, payload) == -1)
        return -1;
    if (header.record_kind != RECORD_KIND_INODE ||
        header.payload_length != INODE_ENCODED_SIZE ||
        header.file_id != expected->file_id ||
        header.file_version != expected->file_version ||
        header.data_slot != slot)
        return -1;
    if (fs_encode_inode(expected, encoded) == -1)
        return -1;
    if (memcmp(payload, encoded, sizeof(encoded)) != 0)
        return -1;
    for (size_t i = INODE_ENCODED_SIZE; i < FS_PAYLOAD_SIZE; i++)
        if (payload[i] != 0xFF)
            return -1;
    *transaction_id = header.transaction_id;
    return 0;
}
int main(int argc, char *argv[])
{
    if (argc != 2) {
        fprintf(stderr, "Usage: %s <fresh-erased-image>\n", argv[0]);
        return 1;
    }
    int fd = open(argv[1], O_RDWR);
    if (fd == -1) {
        perror("Opening image");
        return 1;
    }
    int status = 1;
    const uint64_t now = 1000;
    const uint32_t uid = (uint32_t)getuid();
    const uint32_t gid = (uint32_t)getgid();
    Superblock sb = {
        .magic = FS_MAGIC,
        .format_version = FORMAT_VERSION,
        .page_size = FLASH_PAGE_SIZE,
        .pages_per_block = FLASH_PAGES_PER_BLOCK,
        .block_count = FLASH_BLOCK_COUNT,
        .image_size = FLASH_IMAGE_SIZE
    };
    unsigned char page[FLASH_PAGE_SIZE];
    CHECK(fs_encode_superblock(&sb, page) == 0, "Encode superblock");
    CHECK(flash_program_page(fd, 0, page) == 0,
          "Write superblock; use a fresh erased image");
    CHECK(fsync(fd) == 0, "Sync superblock");
    FsContext fs;
    CHECK(fs_context_init_fresh(fd, &fs, uid, gid, now) == 0,
          "Initialize filesystem context");
    CHECK(fs.fd == fd && fs.inode_count == 1 && fs.dir_entry_count == 0,
          "Initial context");
    CHECK(fs.next_file_id == 2 && fs.next_page_id == 2 &&
          fs.next_transaction_id == 2, "Initial ID counters");
    size_t root_index;
    CHECK(fs_find_inode(&fs, 1, &root_index) == 0, "Find root");
    CHECK(fs.inodes[root_index].inode.type == FS_TYPE_DIRECTORY &&
          fs.inodes[root_index].inode.link_count == 2,
          "Root directory metadata");
    FsInode original_root = fs.inodes[root_index].inode;
    size_t original_root_slot = fs.inodes[root_index].header_slot;
    puts("PASS: fresh initialization and root lookup");
    uint64_t file_id = 0;
    CHECK(fs_create_file(&fs, 1, "notes.txt", 9, 0644,
                         uid, gid, now + 1, &file_id) == 0,
          "Create notes.txt");
    CHECK(file_id == 2 && fs.inode_count == 2 && fs.dir_entry_count == 1,
          "Creation counts and file ID");
      uint64_t work_id, nested_id, child_id, found_id;
      CHECK(fs_mkdir(&fs, 1, "work", 4, 0755,
                  1000, 1000, 12, &work_id) == 0);
      CHECK(fs_lookup_child(&fs, 1, "work", 4, &found_id) == 0);
      CHECK(found_id == work_id);
      CHECK(fs_mkdir(&fs, work_id, "nested", 6, 0755,
                  1000, 1000, 13, &nested_id) == 0);
      CHECK(fs_create_file(&fs, nested_id, "notes.txt", 9, 0644,
                        1000, 1000, 14, &child_id) == 0);
      CHECK(fs_lookup_child(&fs, nested_id, "notes.txt", 9, &found_id) == 0);
      CHECK(found_id == child_id && child_id != id);
      CHECK(fs_lookup_child(&fs, 1, "notes.txt", 9, &found_id) == 0);
      CHECK(found_id == id);
      const unsigned char message[] = "Directory test";
      unsigned char response[sizeof(message)];
      size_t transferred;
      CHECK(fs_write_file(&fs, child_id, 0, message, sizeof(message),
                        15, &transferred) == 0);
      CHECK(transferred == sizeof(message));
      CHECK(fs_read_file(&fs, child_id, 0, response,
                        sizeof(response), &transferred) == 0);
      CHECK(transferred == sizeof(message));
      CHECK(memcmp(response, message, sizeof(message)) == 0);
      size_t work_index, root_index;
      CHECK(fs_find_inode(&fs, work_id, &work_index) == 0);
      CHECK(fs_find_inode(&fs, 1, &root_index) == 0);
      CHECK(fs.inodes[work_index].inode.type == FS_TYPE_DIRECTORY);
      CHECK(fs.inodes[work_index].inode.link_count == 3);
      CHECK(fs.inodes[root_index].inode.link_count == 3);
      CHECK(fs_mkdir(&fs, 1, "work", 4, 0755,
                  1000, 1000, 16, &found_id) == -1);
      CHECK(errno == EEXIST);
      CHECK(fs_mkdir(&fs, id, "bad", 3, 0755,
                  1000, 1000, 16, &found_id) == -1);
      CHECK(errno == ENOTDIR);
      CHECK(fs_lookup_child(&fs, work_id, "missing", 7, &found_id) == -1);
      CHECK(errno == ENOENT);
    CHECK(fs.next_file_id == 3 && fs.next_page_id == 5 &&
          fs.next_transaction_id == 3, "Creation ID counters");
    size_t file_index;
    size_t entry_index;
    CHECK(fs_find_inode(&fs, file_id, &file_index) == 0,
          "Find created inode");
    CHECK(fs_find_dir_entry(&fs, 1, "notes.txt", 9, &entry_index) == 0,
          "Find created name");
    CHECK(fs.dir_entries[entry_index].entry.target_id == file_id,
          "Name points to created inode");
    FsInode file = fs.inodes[file_index].inode;
    CHECK(file.type == FS_TYPE_REGULAR && file.size == 0 &&
          file.file_version == 1 && file.link_count == 1 &&
          file.permissions == 0644 && file.uid == uid && file.gid == gid &&
          file.atime == now + 1 && file.mtime == now + 1 &&
          file.ctime == now + 1, "New file metadata");
    FsInode parent = fs.inodes[root_index].inode;
    CHECK(parent.file_version == original_root.file_version + 1 &&
          parent.mtime == now + 1 && parent.ctime == now + 1 &&
          parent.atime == original_root.atime &&
          parent.link_count == original_root.link_count,
          "Parent metadata update");
    size_t inode_slot = fs.inodes[file_index].header_slot;
    size_t parent_slot = fs.inodes[root_index].header_slot;
    size_t dir_slot = fs.dir_entries[entry_index].header_slot;
    CHECK(inode_slot != parent_slot && inode_slot != dir_slot &&
          parent_slot != dir_slot && parent_slot != original_root_slot,
          "Distinct out-of-place records");
    CHECK(fs.allocator.state[inode_slot] == FS_PAGE_USED &&
          fs.allocator.state[parent_slot] == FS_PAGE_USED &&
          fs.allocator.state[dir_slot] == FS_PAGE_USED,
          "Allocated records marked used");
    puts("PASS: creation, metadata, lookup and allocation");
    FsAllocator saved_allocator = fs.allocator;
    uint64_t saved_file_counter = fs.next_file_id;
    uint64_t saved_page_counter = fs.next_page_id;
    uint64_t saved_transaction_counter = fs.next_transaction_id;
    uint64_t output = UINT64_MAX;
    errno = 0;
    CHECK(fs_create_file(&fs, 1, "notes.txt", 9, 0644,
                         uid, gid, now + 2, &output) == -1 &&
          errno == EEXIST, "Reject duplicate name");
    CHECK(output == UINT64_MAX && fs.inode_count == 2 &&
          fs.dir_entry_count == 1 &&
          fs.next_file_id == saved_file_counter &&
          fs.next_page_id == saved_page_counter &&
          fs.next_transaction_id == saved_transaction_counter,
          "Duplicate rejection leaves outputs and counters unchanged");
    CHECK(fs.allocator.next_hint == saved_allocator.next_hint,
          "Duplicate rejection preserves allocation hint");
    for (size_t i = 0; i < FLASH_PAGE_COUNT; i++)
        CHECK(fs.allocator.state[i] == saved_allocator.state[i],
              "Duplicate rejection preserves allocation map");
    errno = 0;
    CHECK(fs_create_file(&fs, file_id, "child", 5, 0644,
                         uid, gid, now + 2, &output) == -1 &&
          errno == ENOTDIR, "Reject regular file as parent");
    errno = 0;
    CHECK(fs_create_file(&fs, 999, "child", 5, 0644,
                         uid, gid, now + 2, &output) == -1 &&
          errno == ENOENT, "Reject missing parent");
    errno = 0;
    CHECK(fs_create_file(&fs, 1, "bad/name", 8, 0644,
                         uid, gid, now + 2, &output) == -1 &&
          errno == EINVAL, "Reject slash in name");
    puts("PASS: duplicate and invalid-input rejection");
    CHECK(fsync(fd) == 0, "Sync stored records");
    int close_result = close(fd);
    fd = -1;
    CHECK(close_result == 0, "Close image");
    fd = open(argv[1], O_RDONLY);
    CHECK(fd != -1, "Reopen image");
    uint64_t inode_transaction;
    uint64_t parent_transaction;
    uint64_t original_transaction;
    CHECK(verify_inode(fd, inode_slot, &file, &inode_transaction) == 0,
          "Stored file inode survives reopen");
    CHECK(verify_inode(fd, parent_slot, &parent, &parent_transaction) == 0,
          "Stored parent inode survives reopen");
    CHECK(verify_inode(fd, original_root_slot, &original_root,
                       &original_transaction) == 0,
          "Original root record remains unchanged");
    unsigned char payload[FS_PAYLOAD_SIZE];
    PageHeader dir_header;
    CHECK(fs_load_data_record(fd, dir_slot, &dir_header, payload) == 0,
          "Read stored directory record");
    CHECK(dir_header.record_kind == RECORD_KIND_DIR_ENTRY &&
          dir_header.payload_length == FS_DIR_ENTRY_ENCODED_SIZE &&
          dir_header.file_id == 1 &&
          dir_header.file_version == parent.file_version &&
          dir_header.data_slot == dir_slot,
          "Stored directory header");
    FsDirEntry entry;
    CHECK(fs_decode_dir_entry(payload, &entry) == 0,
          "Decode stored directory entry");
    CHECK(entry.parent_id == 1 && entry.target_id == file_id &&
          entry.name_length == 9 && memcmp(entry.name, "notes.txt", 9) == 0,
          "Stored directory entry contents");
    CHECK(inode_transaction == 2 &&
          parent_transaction == inode_transaction &&
          dir_header.transaction_id == inode_transaction &&
          original_transaction == 1,
          "Transaction grouping");
    puts("PASS: records survive reopen and share the correct transaction");
    status = 0;
cleanup:
    if (fd >= 0 && close(fd) == -1) {
        perror("Closing image");
        status = 1;
    }
    if (status == 0)
        puts("ALL CREATE TESTS PASSED");
    return status;
}