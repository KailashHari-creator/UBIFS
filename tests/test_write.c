#define _POSIX_C_SOURCE 200809L
#include "../include/fs_core.h"
#include "../include/fs_store.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
int fs_raw_write_file(FsContext *, uint64_t, uint64_t,
                      const unsigned char *, size_t, uint64_t, size_t *);
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL line %d: %s (errno=%d)\n", __LINE__, #x, errno); exit(EXIT_FAILURE); } } while (0)
int main(void)
{
    char path[] = "/tmp/ubifs-test-XXXXXX";
    int fd = mkstemp(path);
    CHECK(fd >= 0);
    CHECK(unlink(path) == 0);
    unsigned char page[FLASH_PAGE_SIZE];
    memset(page, 0xFF, sizeof(page));
    for (size_t i = 0; i < FLASH_PAGE_COUNT; i++) {
        size_t progress = 0;
        while (progress < sizeof(page)) {
            ssize_t result = write(fd, page + progress, sizeof(page) - progress);
            if (result > 0)
                progress += (size_t)result;
            else if (result == -1 && errno == EINTR)
                continue;
            else {
                if (result == 0)
                    errno = EIO;
                CHECK(0);
            }
        }
    }
    Superblock sb = {
        .magic = FS_MAGIC,
        .format_version = FORMAT_VERSION,
        .page_size = FLASH_PAGE_SIZE,
        .pages_per_block = FLASH_PAGES_PER_BLOCK,
        .block_count = FLASH_BLOCK_COUNT,
        .image_size = FLASH_IMAGE_SIZE
    };
    CHECK(fs_encode_superblock(&sb, page) == 0);
    CHECK(flash_program_page(fd, 0, page) == 0);
    FsContext fs;
    uint32_t uid = (uint32_t)getuid();
    uint32_t gid = (uint32_t)getgid();
    CHECK(fs_context_init_fresh(fd, &fs, uid, gid, 1000) == 0);
    uint64_t id;
    CHECK(fs_create_file(&fs, 1, "notes.txt", 9, 0644,
                         uid, gid, 1001, &id) == 0);
    puts("PASS: fresh image and file creation");
    unsigned char expected[FS_PAYLOAD_SIZE * 5] = {0};
    unsigned char actual[sizeof(expected)];
    size_t initial_size = FS_PAYLOAD_SIZE * 2 + 17;
    for (size_t i = 0; i < initial_size; i++)
        expected[i] = (unsigned char)(i % 251);
    size_t written, count, inode_index, entry_index;
    CHECK(fs_write_file(&fs, id, 0, expected, initial_size, 1002, &written) == 0);
    CHECK(written == initial_size);
    CHECK(fs_read_file(&fs, id, 0, actual, sizeof(actual), &count) == 0);
    CHECK(count == initial_size && memcmp(actual, expected, count) == 0);
    CHECK(fs_find_inode(&fs, id, &inode_index) == 0);
    CHECK(fs.inodes[inode_index].inode.file_version == 2);
    CHECK(fs.inodes[inode_index].inode.size == initial_size);
    CHECK(fs.inodes[inode_index].inode.mtime == 1002);
    CHECK(fs.inodes[inode_index].inode.ctime == 1002);
    CHECK(fs_find_data_entry(&fs, id, 2, 0, &entry_index) == 0);
    size_t old_slot = fs.data_entries[entry_index].header_slot;
    unsigned char before[FLASH_PAGE_SIZE], after[FLASH_PAGE_SIZE];
    CHECK(flash_read_page(fd, old_slot, before) == 0);
    CHECK(fs_find_data_entry(&fs, id, 2, 2, &entry_index) == 0);
    size_t reused_slot = fs.data_entries[entry_index].header_slot;
    puts("PASS: write and read across three pages");
    const unsigned char patch[] = {'A', 'B', 'C', 'D', 'E', 'F'};
    CHECK(fs_write_file(&fs, id, FS_PAYLOAD_SIZE - 3, patch,
                        sizeof(patch), 1003, &written) == 0);
    CHECK(written == sizeof(patch));
    memcpy(expected + FS_PAYLOAD_SIZE - 3, patch, sizeof(patch));
    CHECK(fs_read_file(&fs, id, 0, actual, sizeof(actual), &count) == 0);
    CHECK(count == initial_size && memcmp(actual, expected, count) == 0);
    CHECK(fs_find_data_entry(&fs, id, 3, 0, &entry_index) == 0);
    CHECK(fs.data_entries[entry_index].header_slot != old_slot);
    CHECK(flash_read_page(fd, old_slot, after) == 0);
    CHECK(memcmp(before, after, sizeof(before)) == 0);
    CHECK(fs_find_data_entry(&fs, id, 3, 2, &entry_index) == 0);
    CHECK(fs.data_entries[entry_index].header_slot == reused_slot);
    CHECK(fs_read_file(&fs, id, FS_PAYLOAD_SIZE - 2, actual, 7, &count) == 0);
    CHECK(count == 7 && memcmp(actual, expected + FS_PAYLOAD_SIZE - 2, 7) == 0);
    puts("PASS: boundary overwrite, old record preservation and page reuse");
    size_t gap_offset = FS_PAYLOAD_SIZE * 4 + 9;
    const unsigned char tail[] = {'H', 'E', 'L', 'L', 'O'};
    CHECK(fs_write_file(&fs, id, gap_offset, tail, sizeof(tail), 1004, &written) == 0);
    CHECK(written == sizeof(tail));
    memcpy(expected + gap_offset, tail, sizeof(tail));
    size_t final_size = gap_offset + sizeof(tail);
    CHECK(fs_read_file(&fs, id, 0, actual, sizeof(actual), &count) == 0);
    CHECK(count == final_size && memcmp(actual, expected, count) == 0);
    CHECK(fs_read_file(&fs, id, final_size, actual, 1, &count) == 0);
    CHECK(count == 0);
    uint64_t version = fs.inodes[inode_index].inode.file_version;
    CHECK(fs_write_file(&fs, id, 0, NULL, 0, 1005, &written) == 0);
    CHECK(written == 0 && fs.inodes[inode_index].inode.file_version == version);
    puts("PASS: file growth, zero-filled gaps, EOF and zero-length write");
    uint64_t work_id, nested_id, child_id, found_id;
    CHECK(fs_mkdir(&fs, 1, "work", 4, 0755, uid, gid, 1005, &work_id) == 0);
    CHECK(fs_lookup_child(&fs, 1, "work", 4, &found_id) == 0);
    CHECK(found_id == work_id);
    CHECK(fs_mkdir(&fs, work_id, "nested", 6, 0755, uid, gid, 1006, &nested_id) == 0);
    CHECK(fs_create_file(&fs, nested_id, "notes.txt", 9, 0644,
                         uid, gid, 1007, &child_id) == 0);
    CHECK(fs_lookup_child(&fs, nested_id, "notes.txt", 9, &found_id) == 0);
    CHECK(found_id == child_id && found_id != id);
    CHECK(fs_lookup_child(&fs, 1, "notes.txt", 9, &found_id) == 0);
    CHECK(found_id == id);
    CHECK(fs_write_file(&fs, child_id, 0, tail, sizeof(tail), 1008, &written) == 0);
    CHECK(fs_read_file(&fs, child_id, 0, actual, sizeof(actual), &count) == 0);
    CHECK(count == sizeof(tail) && memcmp(actual, tail, count) == 0);
    size_t work_index, root_index;
    CHECK(fs_find_inode(&fs, work_id, &work_index) == 0);
    CHECK(fs_find_inode(&fs, 1, &root_index) == 0);
    CHECK(fs.inodes[work_index].inode.link_count == 3);
    CHECK(fs.inodes[root_index].inode.link_count == 3);
    CHECK(fs_mkdir(&fs, 1, "work", 4, 0755, uid, gid, 1009, &found_id) == -1);
    CHECK(errno == EEXIST);
    CHECK(fs_mkdir(&fs, id, "bad", 3, 0755, uid, gid, 1009, &found_id) == -1);
    CHECK(errno == ENOTDIR);
    CHECK(fs_lookup_child(&fs, work_id, "missing", 7, &found_id) == -1);
    CHECK(errno == ENOENT);
    puts("PASS: nested directories, name lookup and independent files");
    CHECK(fs_write_file(&fs, 1, 0, tail, 1, 1010, &written) == -1);
    CHECK(errno == EISDIR && written == 0);
    CHECK(fs_write_file(&fs, id, UINT64_MAX, tail, 1, 1010, &written) == -1);
    CHECK(errno == EOVERFLOW && written == 0);
    FsContext full = fs;
    for (size_t i = 0; i < FLASH_PAGE_COUNT; i++)
        if (full.allocator.state[i] == FS_PAGE_FREE)
            full.allocator.state[i] = FS_PAGE_UNAVAILABLE;
    CHECK(fs_write_file(&full, id, 0, tail, 1, 1010, &written) == -1);
    CHECK(errno == ENOSPC && written == 0);
    CHECK(full.inodes[inode_index].inode.file_version == version);
    CHECK(full.data_entry_count == fs.data_entry_count);
    CHECK(full.next_page_id == fs.next_page_id);
    CHECK(fs_read_file(&fs, id, 0, actual, sizeof(actual), &count) == 0);
    CHECK(count == final_size && memcmp(actual, expected, count) == 0);
    puts("PASS: invalid writes and space exhaustion");
    CHECK(fs_lookup_path(&fs, "/", &found_id) == 0 && found_id == 1);
    CHECK(fs_lookup_path(&fs, "/notes.txt", &found_id) == 0 && found_id == id);
    CHECK(fs_lookup_path(&fs, "/work/nested/notes.txt", &found_id) == 0);
    CHECK(found_id == child_id);
    CHECK(fs_lookup_path(&fs, "//work///nested/./../nested/notes.txt",
                        &found_id) == 0);
    CHECK(found_id == child_id);
    CHECK(fs_lookup_path(&fs, "/../../", &found_id) == 0 && found_id == 1);
    CHECK(fs_lookup_path(&fs, "/work/nested/", &found_id) == 0);
    CHECK(found_id == nested_id);
    found_id = UINT64_MAX;
    CHECK(fs_lookup_path(&fs, "/notes.txt/child", &found_id) == -1);
    CHECK(errno == ENOTDIR && found_id == UINT64_MAX);
    CHECK(fs_lookup_path(&fs, "/notes.txt/", &found_id) == -1);
    CHECK(errno == ENOTDIR);
    CHECK(fs_lookup_path(&fs, "/notes.txt/..", &found_id) == -1);
    CHECK(errno == ENOTDIR);
    CHECK(fs_lookup_path(&fs, "/work/missing", &found_id) == -1);
    CHECK(errno == ENOENT);
    CHECK(fs_lookup_path(&fs, "work", &found_id) == -1);
    CHECK(errno == EINVAL);
    FsInode metadata;
    CHECK(fs_stat(&fs, id, &metadata) == 0);
    CHECK(metadata.file_id == id && metadata.size == final_size);
    CHECK(metadata.type == FS_TYPE_REGULAR && metadata.permissions == 0644);
    CHECK(metadata.file_version == version);
    CHECK(metadata.uid == uid && metadata.gid == gid);
    size_t cursor = 0, listed = 0;
    int list_result;
    FsDirEntry listed_entry;
    unsigned int seen = 0;
    while ((list_result = fs_readdir(&fs, 1, &cursor, &listed_entry)) == 1) {
        CHECK(listed_entry.parent_id == 1);
        if (listed_entry.target_id == id)
            seen |= 1;
        else if (listed_entry.target_id == work_id)
            seen |= 2;
        else
            CHECK(0);
        listed++;
    }
    CHECK(list_result == 0 && listed == 2 && seen == 3);
    CHECK(fs_readdir(&fs, 1, &cursor, &listed_entry) == 0);
    cursor = 0;
    CHECK(fs_readdir(&fs, nested_id, &cursor, &listed_entry) == 1);
    CHECK(listed_entry.target_id == child_id && listed_entry.name_length == 9);
    CHECK(memcmp(listed_entry.name, "notes.txt", 9) == 0);
    CHECK(fs_readdir(&fs, nested_id, &cursor, &listed_entry) == 0);
    cursor = 0;
    CHECK(fs_readdir(&fs, id, &cursor, &listed_entry) == -1);
    CHECK(errno == ENOTDIR);
    puts("PASS: paths, dot components, metadata and directory enumeration");
    CHECK(fs_sync(&fs) == 0);
    FsContext mounted;
    CHECK(fs_mount(fd, &mounted) == 0);
    CHECK(mounted.inode_count == fs.inode_count);
    CHECK(mounted.dir_entry_count == fs.dir_entry_count);
    CHECK(mounted.data_entry_count == fs.data_entry_count);
    CHECK(mounted.next_page_id == fs.next_page_id);
    CHECK(mounted.next_file_id == fs.next_file_id);
    CHECK(mounted.next_transaction_id == fs.next_transaction_id);
    CHECK(fs_lookup_path(&mounted, "/work/nested/notes.txt", &found_id) == 0);
    CHECK(found_id == child_id);
    CHECK(fs_read_file(&mounted, id, 0, actual, sizeof(actual), &count) == 0);
    CHECK(count == final_size && memcmp(actual, expected, count) == 0);
    FsContext incomplete = mounted;
    const unsigned char abandoned[] = "UNCOMMITTED";
    CHECK(fs_raw_write_file(&incomplete, id, 0, abandoned,
                            sizeof(abandoned), 2000, &written) == 0);
    CHECK(fs_sync(&incomplete) == 0);
    FsContext recovered;
    CHECK(fs_mount(fd, &recovered) == 0);
    CHECK(fs_read_file(&recovered, id, 0, actual, sizeof(actual), &count) == 0);
    CHECK(count == final_size && memcmp(actual, expected, count) == 0);
    CHECK(recovered.next_page_id >= incomplete.next_page_id);
    CHECK(recovered.next_transaction_id >= incomplete.next_transaction_id);
    CHECK(fs_write_file(&recovered, id, 0, tail,
                        sizeof(tail), 2001, &written) == 0);
    memcpy(expected, tail, sizeof(tail));
    CHECK(fs_mount(fd, &mounted) == 0);
    CHECK(fs_read_file(&mounted, id, 0, actual, sizeof(actual), &count) == 0);
    CHECK(count == final_size && memcmp(actual, expected, count) == 0);
    fs = mounted;
    puts("PASS: remount, incomplete transaction rejection and continued writing");
    CHECK(close(fd) == 0);
    puts("ALL WRITE AND DIRECTORY TESTS PASSED");
    return 0;
}