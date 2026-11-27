#define _POSIX_C_SOURCE 200809L
#define FUSE_USE_VERSION 31
#include <fuse.h>
#include "../include/fs_core.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <sys/file.h>
#include <time.h>
#include <unistd.h>
static FsContext mounted;
static uint64_t now_seconds(void)
{
    time_t now = time(NULL);
    return now < 0 ? 0 : (uint64_t)now;
}
static int identify(const char *path, struct fuse_file_info *fi, uint64_t *id)
{
    if (fi != NULL && fi->fh != 0) {
        *id = fi->fh;
        return 0;
    }
    return fs_lookup_path(&mounted, path, id);
}
static int split_parent(const char *path, uint64_t *parent, const char **name)
{
    if (path == NULL || path[0] != '/')
        return -EINVAL;
    const char *slash = strrchr(path, '/');
    *name = slash + 1;
    size_t length = strlen(*name);
    if (length == 0)
        return -EINVAL;
    if (length > FS_NAME_MAX)
        return -ENAMETOOLONG;
    char prefix[4096];
    size_t parent_length = (size_t)(slash - path);
    if (parent_length >= sizeof(prefix))
        return -ENAMETOOLONG;
    if (parent_length == 0)
        strcpy(prefix, "/");
    else {
        memcpy(prefix, path, parent_length);
        prefix[parent_length] = '\0';
    }
    if (fs_lookup_path(&mounted, prefix, parent) == -1)
        return -errno;
    return 0;
}
static int demo_getattr(const char *path, struct stat *st,
                         struct fuse_file_info *fi)
{
    uint64_t id;
    FsInode inode;
    if ((fi != NULL && fi->fh != 0 ? identify(path, fi, &id) :
         fs_lookup_path_follow(&mounted, path, 0, &id)) == -1 ||
        fs_stat(&mounted, id, &inode) == -1)
        return -errno;
    if (inode.size > INT64_MAX)
        return -EOVERFLOW;
    memset(st, 0, sizeof(*st));
    st->st_ino = (ino_t)inode.file_id;
    st->st_mode = (mode_t)inode.permissions |
                  (inode.type == FS_TYPE_DIRECTORY ? S_IFDIR :
                   inode.type == FS_TYPE_SYMLINK ? S_IFLNK : S_IFREG);
    st->st_nlink = (nlink_t)inode.link_count;
    st->st_uid = (uid_t)inode.uid;
    st->st_gid = (gid_t)inode.gid;
    st->st_size = (off_t)inode.size;
    st->st_atime = (time_t)inode.atime;
    st->st_mtime = (time_t)inode.mtime;
    st->st_ctime = (time_t)inode.ctime;
    st->st_blksize = FLASH_PAGE_SIZE;
    st->st_blocks = (blkcnt_t)((inode.size + 511) / 512);
    return 0;
}
static int demo_readdir(const char *path, void *buffer, fuse_fill_dir_t filler,
                         off_t offset, struct fuse_file_info *fi,
                         enum fuse_readdir_flags flags)
{
    (void)fi;
    (void)flags;
    if (offset < 0)
        return -EINVAL;
    uint64_t id;
    FsInode inode;
    if (fs_lookup_path(&mounted, path, &id) == -1 ||
        fs_stat(&mounted, id, &inode) == -1)
        return -errno;
    if (inode.type != FS_TYPE_DIRECTORY)
        return -ENOTDIR;
    if ((uint64_t)offset > mounted.dir_entry_count + 2)
        return -EINVAL;
    if (offset == 0 && filler(buffer, ".", NULL, 1, 0))
        return 0;
    if (offset <= 1 && filler(buffer, "..", NULL, 2, 0))
        return 0;
    size_t cursor = offset > 2 ? (size_t)offset - 2 : 0;
    FsDirEntry entry;
    int result;
    while ((result = fs_readdir(&mounted, id, &cursor, &entry)) == 1) {
        if (entry.name_length == 0 || entry.name_length > FS_NAME_MAX)
            return -EIO;
        char name[FS_NAME_MAX + 1];
        memcpy(name, entry.name, entry.name_length);
        name[entry.name_length] = '\0';
        if (filler(buffer, name, NULL, (off_t)(cursor + 2), 0))
            return 0;
    }
    return result == -1 ? -errno : 0;
}
static int demo_open(const char *path, struct fuse_file_info *fi)
{
    uint64_t id;
    FsInode inode;
    if (fs_lookup_path(&mounted, path, &id) == -1 ||
        fs_stat(&mounted, id, &inode) == -1)
        return -errno;
    if (inode.type == FS_TYPE_DIRECTORY)
        return -EISDIR;
    if (fi->flags & O_TRUNC) {
        if ((fi->flags & O_ACCMODE) == O_RDONLY)
            return -EACCES;
        if (fs_truncate_file(&mounted, id, 0, now_seconds()) == -1)
            return -errno;
    }
    fi->fh = id;
    fi->direct_io = 1;
    return 0;
}
static int demo_create(const char *path, mode_t mode, struct fuse_file_info *fi)
{
    uint64_t parent, id;
    const char *name;
    int result = split_parent(path, &parent, &name);
    if (result != 0)
        return result;
    struct fuse_context *context = fuse_get_context();
    uint16_t permissions = (uint16_t)(mode & 0777 & ~context->umask);
    if (fs_create_file(&mounted, parent, name, strlen(name), permissions,
                       context->uid, context->gid, now_seconds(), &id) == -1)
        return -errno;
    fi->fh = id;
    fi->direct_io = 1;
    return 0;
}
static int demo_mkdir(const char *path, mode_t mode)
{
    uint64_t parent, id;
    const char *name;
    int result = split_parent(path, &parent, &name);
    if (result != 0)
        return result;
    struct fuse_context *context = fuse_get_context();
    uint16_t permissions = (uint16_t)(mode & 0777 & ~context->umask);
    if (fs_mkdir(&mounted, parent, name, strlen(name), permissions,
                 context->uid, context->gid, now_seconds(), &id) == -1)
        return -errno;
    return 0;
}
static int demo_read(const char *path, char *buffer, size_t size,
                      off_t offset, struct fuse_file_info *fi)
{
    if (offset < 0 || size > INT_MAX)
        return -EINVAL;
    uint64_t id;
    if (identify(path, fi, &id) == -1)
        return -errno;
    size_t count;
    int result = fs_read_file(&mounted, id, (uint64_t)offset,
                               (unsigned char *)buffer, size, &count);
    if (result == -1 && count == 0)
        return -errno;
    return (int)count;
}
static int demo_write(const char *path, const char *buffer, size_t size,
                       off_t offset, struct fuse_file_info *fi)
{
    if (offset < 0 || size > INT_MAX)
        return -EINVAL;
    uint64_t id;
    if (identify(path, fi, &id) == -1)
        return -errno;
    if (fi != NULL && (fi->flags & O_APPEND)) {
        FsInode inode;
        if (fs_stat(&mounted, id, &inode) == -1)
            return -errno;
        offset = (off_t)inode.size;
    }
    size_t count;
    if (fs_write_file(&mounted, id, (uint64_t)offset,
                      (const unsigned char *)buffer, size,
                      now_seconds(), &count) == -1)
        return -errno;
    if (fi != NULL && (fi->flags & (O_SYNC | O_DSYNC)) && fs_sync(&mounted) == -1)
        return -errno;
    return (int)count;
}
static int demo_truncate(const char *path, off_t size, struct fuse_file_info *fi)
{
    if (size < 0)
        return -EINVAL;
    uint64_t id;
    if (identify(path, fi, &id) == -1)
        return -errno;
    if (fs_truncate_file(&mounted, id, (uint64_t)size, now_seconds()) == -1)
        return -errno;
    return 0;
}
static int demo_fsync(const char *path, int datasync, struct fuse_file_info *fi)
{
    (void)path;
    (void)datasync;
    (void)fi;
    return fs_sync(&mounted) == -1 ? -errno : 0;
}
static int demo_statfs(const char *path, struct statvfs *st)
{
    (void)path;
    memset(st, 0, sizeof(*st));
    st->f_bsize = FLASH_PAGE_SIZE;
    st->f_frsize = FLASH_PAGE_SIZE;
    st->f_blocks = FLASH_PAGE_COUNT - 2 * FLASH_PAGES_PER_BLOCK;
    for (size_t i = 0; i < FLASH_PAGE_COUNT; i++)
        if (mounted.allocator.state[i] == FS_PAGE_FREE)
            st->f_bfree++;
    st->f_bavail = st->f_bfree;
    st->f_files = FS_MAX_INODES;
    st->f_ffree = FS_MAX_INODES - mounted.inode_count;
    st->f_favail = st->f_ffree;
    st->f_namemax = FS_NAME_MAX;
    if (mounted.read_only)
        st->f_flag |= ST_RDONLY;
    return 0;
}
static void *demo_init(struct fuse_conn_info *connection, struct fuse_config *config)
{
    connection->want &= ~FUSE_CAP_WRITEBACK_CACHE;
    config->kernel_cache = 0;
    config->direct_io = 1;
    config->entry_timeout = 0;
    config->attr_timeout = 0;
    config->negative_timeout = 0;
    return &mounted;
}
static int demo_unlink(const char *path)
{
    uint64_t parent;
    const char *name;
    int result = split_parent(path, &parent, &name);
    if (result)
        return result;
    return fs_unlink(&mounted, parent, name, now_seconds()) == -1 ? -errno : 0;
}
static int demo_rmdir(const char *path)
{
    uint64_t parent;
    const char *name;
    int result = split_parent(path, &parent, &name);
    if (result)
        return result;
    return fs_rmdir(&mounted, parent, name, now_seconds()) == -1 ? -errno : 0;
}
static int demo_link(const char *from, const char *to)
{
    uint64_t id, parent;
    const char *name;
    if (fs_lookup_path_follow(&mounted, from, 0, &id) == -1)
        return -errno;
    int result = split_parent(to, &parent, &name);
    if (result)
        return result;
    return fs_link(&mounted, id, parent, name, now_seconds()) == -1 ? -errno : 0;
}
static int demo_symlink(const char *target, const char *path)
{
    uint64_t parent, id;
    const char *name;
    int result = split_parent(path, &parent, &name);
    if (result)
        return result;
    struct fuse_context *context = fuse_get_context();
    return fs_symlink(&mounted, parent, name, target, context->uid,
               context->gid, now_seconds(), &id) == -1 ? -errno : 0;
}
static int demo_readlink(const char *path, char *buffer, size_t size)
{
    if (size == 0)
        return -EINVAL;
    uint64_t id;
    size_t length;
    if (fs_lookup_path_follow(&mounted, path, 0, &id) == -1 ||
        fs_readlink(&mounted, id, buffer, size - 1, &length) == -1)
        return -errno;
    buffer[length] = '\0';
    return 0;
}
static int demo_rename(const char *from, const char *to, unsigned int flags)
{
    if (flags & ~1U)
        return -EINVAL;
    uint64_t from_parent, to_parent, id;
    const char *from_name, *to_name;
    int result = split_parent(from, &from_parent, &from_name);
    if (result)
        return result;
    result = split_parent(to, &to_parent, &to_name);
    if (result)
        return result;
    if (flags & 1U) {
        if (fs_lookup_path_follow(&mounted, to, 0, &id) == 0)
            return -EEXIST;
        if (errno != ENOENT)
            return -errno;
    }
    return fs_rename(&mounted, from_parent, from_name, to_parent,
                     to_name, now_seconds()) == -1 ? -errno : 0;
}
static int demo_flush(const char *path, struct fuse_file_info *fi)
{
    (void)path;
    (void)fi;
    return fs_sync(&mounted) == -1 ? -errno : 0;
}

static const struct fuse_operations operations = {
    .init = demo_init,
    .unlink = demo_unlink,
    .rmdir = demo_rmdir,
    .rename = demo_rename,
    .link = demo_link,
    .symlink = demo_symlink,
    .readlink = demo_readlink,
    .flush = demo_flush,
    .release = demo_flush,
    .getattr = demo_getattr,
    .readdir = demo_readdir,
    .open = demo_open,
    .create = demo_create,
    .mkdir = demo_mkdir,
    .read = demo_read,
    .write = demo_write,
    .truncate = demo_truncate,
    .fsync = demo_fsync,
    .fsyncdir = demo_fsync,
    .statfs = demo_statfs
};
int main(int argc, char **argv)
{
    if (argc != 3 && argc != 4) {
        fprintf(stderr, "Usage: %s <image> <mountpoint> [snapshot-name]\n", argv[0]);
        return 1;
    }
    int snapshot = argc == 4;
    int fd = open(argv[1], (snapshot ? O_RDONLY : O_RDWR) | O_CLOEXEC);
    if (fd == -1) {
        perror("Opening image");
        return 1;
    }
    if (flock(fd, (snapshot ? LOCK_SH : LOCK_EX) | LOCK_NB) == -1) {
        perror("Locking image; unmount other views first");
        close(fd);
        return 1;
    }
    int loaded = snapshot ? fs_open_snapshot(fd, argv[3], &mounted) :
                            fs_mount(fd, &mounted);
    if (loaded == -1) {
        perror("Recovering image");
        close(fd);
        return 1;
    }
    if (!snapshot && fs_set_writeback(&mounted, 1) == -1) {
        perror("Enabling filesystem write-back");
        close(fd);
        return 1;
    }
    char *arguments[] = {
        argv[0], "-f", "-s", "-o",
        snapshot ? "default_permissions,ro" : "default_permissions",
        argv[2], NULL
    };
    int result = fuse_main(6, arguments, &operations, &mounted);
    if ((snapshot ? fs_sync(&mounted) : fs_set_writeback(&mounted, 0)) == -1) {
        perror("Syncing image");
        result = 1;
    }
    if (close(fd) == -1) {
        perror("Closing image");
        result = 1;
    }
    return result;
}
