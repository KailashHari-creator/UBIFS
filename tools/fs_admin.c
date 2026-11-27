#define _POSIX_C_SOURCE 200809L
#include "../include/fs_core.h"
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <time.h>
#include <unistd.h>
static int print_file(const FsContext *fs, uint64_t id)
{
    unsigned char buffer[FS_PAYLOAD_SIZE];
    uint64_t offset = 0;
    for (;;) {
        size_t count;
        if (fs_read_file(fs, id, offset, buffer, sizeof(buffer), &count) == -1)
            return -1;
        if (count == 0)
            break;
        if (fwrite(buffer, 1, count, stdout) != count) {
            errno = EIO;
            return -1;
        }
        offset += count;
    }
    if (fflush(stdout) == EOF)
        return -1;
    return 0;
}
static int command(int fd, FsContext *fs, int argc, char **argv)
{
    const char *action = argv[2];
    if (strcmp(action, "snapshot") == 0) {
        time_t now = time(NULL);
        if (now == (time_t)-1)
            return -1;
        if (fs_snapshot_create(fs, argv[3], (uint64_t)now) == -1)
            return -1;
        printf("Snapshot %s: transaction %" PRIu64 "\n", argv[3],
               fs->snapshots[fs->snapshot_count - 1].transaction_id);
        return 0;
    }
    if (strcmp(action, "snapshots") == 0) {
        puts("NAME  TRANSACTION  CREATED");
        for (size_t i = 0; i < fs->snapshot_count; i++)
            printf("%s  %" PRIu64 "  %" PRIu64 "\n", fs->snapshots[i].name,
                   fs->snapshots[i].transaction_id, fs->snapshots[i].created_at);
        return 0;
    }
    uint64_t id;
    FsInode inode;
    if (fs_lookup_path(fs, argv[3], &id) == -1 || fs_stat(fs, id, &inode) == -1)
        return -1;
    if (inode.type != FS_TYPE_REGULAR) {
        errno = EISDIR;
        return -1;
    }
    FsContext view;
    if (argc == 5) {
        char *end;
        errno = 0;
        uint64_t version = (uint64_t)strtoull(argv[4], &end, 10);
        if (errno != 0 || end == argv[4] || *end != '\0' ||
            argv[4][0] == '-' || version == 0) {
            errno = EINVAL;
            return -1;
        }
        if (fs_open_version(fd, id, version, &view) == -1)
            return -1;
        return print_file(&view, id);
    }
    puts("VERSION  BYTES  TRANSACTION");
    for (uint64_t version = 1;; version++) {
        FsInode historical;
        if (fs_open_version(fd, id, version, &view) == -1 ||
            fs_stat(&view, id, &historical) == -1)
            return -1;
        printf("%" PRIu64 "  %" PRIu64 "  %" PRIu64 "\n",
               version, historical.size, view.last_transaction_id);
        if (version == inode.file_version)
            break;
    }
    return 0;
}
int main(int argc, char **argv)
{
    int valid = argc == 4 &&
                (strcmp(argv[2], "snapshot") == 0 ||
                 strcmp(argv[2], "history") == 0);
    valid = valid || (argc == 3 && strcmp(argv[2], "snapshots") == 0);
    valid = valid || (argc == 5 && strcmp(argv[2], "cat-version") == 0);
    if (!valid) {
        fprintf(stderr, "Usage:\n  %s <image> snapshot <name>\n"
                        "  %s <image> snapshots\n"
                        "  %s <image> history <path>\n"
                        "  %s <image> cat-version <path> <version>\n",
                argv[0], argv[0], argv[0], argv[0]);
        return 1;
    }
    int editing = strcmp(argv[2], "snapshot") == 0;
    int fd = open(argv[1], (editing ? O_RDWR : O_RDONLY) | O_CLOEXEC);
    if (fd == -1) {
        perror("Opening image");
        return 1;
    }
    if (flock(fd, (editing ? LOCK_EX : LOCK_SH) | LOCK_NB) == -1) {
        perror("Image is in use; unmount it first");
        close(fd);
        return 1;
    }
    FsContext fs;
    int result = fs_mount(fd, &fs);
    if (result == 0)
        result = command(fd, &fs, argc, argv);
    if (result == -1)
        perror("Filesystem command");
    if (close(fd) == -1) {
        perror("Closing image");
        return 1;
    }
    return result == 0 ? 0 : 1;
}