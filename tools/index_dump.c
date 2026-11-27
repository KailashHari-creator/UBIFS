#define _POSIX_C_SOURCE 200809L
#include "../include/fs_index.h"
#include <fcntl.h>
#include <stdio.h>
#include <sys/file.h>
#include <unistd.h>
int main(int argc, char **argv)
{
    if (argc != 2) {
        fprintf(stderr, "Usage: %s <unmounted-image>\n", argv[0]);
        return 1;
    }
    int fd = open(argv[1], O_RDONLY);
    if (fd == -1) {
        perror("Opening image");
        return 1;
    }
    if (flock(fd, LOCK_SH | LOCK_NB) == -1) {
        perror("Image is in use");
        close(fd);
        return 1;
    }
    FsContext fs;
    int result = fs_mount(fd, &fs);
    if (result == 0)
        result = fs_index_dump(&fs, stdout);
    if (result == -1)
        perror("Reading index");
    if (close(fd) == -1)
        return 1;
    return result == 0 ? 0 : 1;
}