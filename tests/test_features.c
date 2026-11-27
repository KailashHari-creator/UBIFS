#define _POSIX_C_SOURCE 200809L
#include "../include/fs_core.h"
#include "../include/ubi.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#define CHECK(x) do { if (!(x)) { fprintf(stderr,"FAIL %d: %s errno=%d\n",__LINE__,#x,errno); exit(1); } } while (0)
static void contents(const FsContext *fs, uint64_t id, const char *expected)
{
    unsigned char buffer[100];
    size_t length;
    CHECK(fs_read_file(fs,id,0,buffer,sizeof(buffer),&length)==0);
    CHECK(length==strlen(expected) && memcmp(buffer,expected,length)==0);
}
static int open_image(const char *name, FsContext *fs)
{
    int fd=open(name,O_RDWR);
    CHECK(fd>=0 && fs_mount(fd,fs)==0);
    return fd;
}
static void cache_and_links(const char *name)
{
    FsContext fs, disk, snapshot;
    int fd=open_image(name,&fs);
    uint64_t id, other;
    size_t count;
    CHECK(fs_create_file(&fs,1,"notes",5,0644,1,1,1,&id)==0);
    CHECK(fs_set_writeback(&fs,1)==0);
    UbiStats before, after;
    ubi_get_stats(&before);
    CHECK(fs_write_file(&fs,id,0,(const unsigned char *)"ABC",3,2,&count)==0 && count==3);
    CHECK(fs_write_file(&fs,id,3,(const unsigned char *)"DE",2,3,&count)==0);
    CHECK(fs_write_file(&fs,id,1,(const unsigned char *)"b",1,4,&count)==0);
    contents(&fs,id,"AbCDE");
    FsInode inode;
    CHECK(fs_stat(&fs,id,&inode)==0 && inode.size==5);
    ubi_get_stats(&after);
    CHECK(before.page_programs==after.page_programs);
    CHECK(fs_mount(fd,&disk)==0);
    contents(&disk,id,"");
    CHECK(fs_snapshot_create(&fs,"before",5)==0);
    CHECK(fs_open_snapshot(fd,"before",&snapshot)==0);
    contents(&snapshot,id,"AbCDE");
    CHECK(fs_link(&fs,id,1,"alias",6)==0);
    CHECK(fs_stat(&fs,id,&inode)==0 && inode.link_count==2);
    CHECK(fs_rename(&fs,1,"notes",1,"alias",6)==0);
    CHECK(fs_lookup_path(&fs,"/notes",&other)==0 && other==id);
    CHECK(fs_lookup_path(&fs,"/alias",&other)==0 && other==id);
    CHECK(fs_write_file(&fs,id,0,(const unsigned char *)"NEW",3,7,&count)==0);
    contents(&fs,other,"NEWDE");
    CHECK(fs_unlink(&fs,1,"notes",8)==0);
    CHECK(fs_lookup_path(&fs,"/notes",&other)==-1 && errno==ENOENT);
    contents(&fs,id,"NEWDE");
    CHECK(fs_unlink(&fs,1,"alias",9)==0);
    CHECK(fs_stat(&fs,id,&inode)==0 && inode.link_count==0);
    contents(&fs,id,"NEWDE");
    CHECK(fs_write_file(&fs,id,0,(const unsigned char *)"OPEN",4,10,&count)==0);
    CHECK(fs_sync(&fs)==0);
    contents(&fs,id,"OPENE");
    CHECK(fs_set_writeback(&fs,0)==0);
    CHECK(fs_mount(fd,&disk)==0);
    CHECK(fs_lookup_path(&disk,"/alias",&other)==-1 && errno==ENOENT);
    CHECK(fs_open_snapshot(fd,"before",&snapshot)==0);
    contents(&snapshot,id,"AbCDE");
    CHECK(close(fd)==0);
}
static void namespace_and_symlinks(const char *name)
{
    FsContext fs, disk;
    int fd=open_image(name,&fs);
    uint64_t dir, file, sym, absolute, loop, id;
    size_t count;
    CHECK(fs_mkdir(&fs,1,"dir",3,0755,1,1,1,&dir)==0);
    CHECK(fs_create_file(&fs,dir,"x",1,0644,1,1,2,&file)==0);
    CHECK(fs_write_file(&fs,file,0,(const unsigned char *)"value",5,3,&count)==0);
    CHECK(fs_symlink(&fs,1,"relative","dir/x",1,1,4,&sym)==0);
    CHECK(fs_symlink(&fs,1,"absolute","/dir/x",1,1,5,&absolute)==0);
    CHECK(fs_lookup_path(&fs,"/relative",&id)==0 && id==file);
    CHECK(fs_lookup_path(&fs,"/absolute",&id)==0 && id==file);
    CHECK(fs_lookup_path_follow(&fs,"/relative",0,&id)==0 && id==sym);
    char target[64]={0};
    CHECK(fs_readlink(&fs,sym,target,sizeof(target),&count)==0);
    CHECK(count==5 && memcmp(target,"dir/x",5)==0);
    CHECK(fs_link(&fs,dir,1,"bad",6)==-1 && errno==EPERM);
    CHECK(fs_rmdir(&fs,1,"dir",6)==-1 && errno==ENOTEMPTY);
    CHECK(fs_rename(&fs,1,"dir",dir,"cycle",6)==-1 && errno==EINVAL);
    CHECK(fs_symlink(&fs,1,"loop","loop",1,1,7,&loop)==0);
    CHECK(fs_lookup_path(&fs,"/loop",&id)==-1 && errno==ELOOP);
    CHECK(fs_lookup_path(&fs,"/relative/",&id)==-1 && errno==ENOTDIR);
    CHECK(fs_rename(&fs,dir,"x",1,"moved",8)==0);
    CHECK(fs_lookup_path(&fs,"/moved",&id)==0 && id==file);
    CHECK(fs_lookup_path(&fs,"/relative",&id)==-1 && errno==ENOENT);
    CHECK(fs_rmdir(&fs,1,"dir",9)==0);
    CHECK(fs_unlink(&fs,1,"relative",10)==0);
    contents(&fs,file,"value");
    CHECK(fs_create_file(&fs,1,"victim",6,0644,1,1,11,&id)==0);
    CHECK(fs_rename(&fs,1,"moved",1,"victim",12)==0);
    CHECK(fs_lookup_path(&fs,"/victim",&id)==0 && id==file);
    CHECK(fs_mount(fd,&disk)==0);
    CHECK(fs_lookup_path(&disk,"/victim",&id)==0 && id==file);
    contents(&disk,id,"value");
    CHECK(fs_lookup_path_follow(&disk,"/absolute",0,&id)==0 && id==absolute);
    uint64_t left, right, sub, victim;
    CHECK(fs_mkdir(&fs,1,"left",4,0755,1,1,13,&left)==0);
    CHECK(fs_mkdir(&fs,1,"right",5,0755,1,1,13,&right)==0);
    CHECK(fs_mkdir(&fs,left,"sub",3,0755,1,1,13,&sub)==0);
    CHECK(fs_mkdir(&fs,right,"victim",6,0755,1,1,13,&victim)==0);
    CHECK(fs_rename(&fs,left,"sub",right,"victim",14)==0);
    FsInode inode;
    CHECK(fs_stat(&fs,left,&inode)==0 && inode.link_count==2);
    CHECK(fs_stat(&fs,right,&inode)==0 && inode.link_count==3);
    CHECK(fs_lookup_path(&fs,"/right/victim/..",&id)==0 && id==right);
    CHECK(fs_mount(fd,&disk)==0);
    CHECK(fs_lookup_path(&disk,"/right/victim",&id)==0 && id==sub);
    CHECK(close(fd)==0);
}
static void pressure(const char *name)
{
    FsContext fs, disk;
    int fd=open_image(name,&fs);
    uint64_t ids[9];
    for(size_t i=0;i<9;i++) {
        char name[16];
        snprintf(name,sizeof(name),"f%zu",i);
        CHECK(fs_create_file(&fs,1,name,strlen(name),0644,1,1,1,&ids[i])==0);
    }
    CHECK(fs_set_writeback(&fs,1)==0);
    UbiStats before, after;
    ubi_get_stats(&before);
    size_t written;
    for(size_t i=0;i<8;i++)
        CHECK(fs_write_file(&fs,ids[i],0,(const unsigned char *)"x",1,2,&written)==0);
    ubi_get_stats(&after);
    CHECK(before.page_programs==after.page_programs);
    CHECK(fs_write_file(&fs,ids[8],0,(const unsigned char *)"y",1,2,&written)==0);
    ubi_get_stats(&after);
    CHECK(after.page_programs>before.page_programs);
    CHECK(fs_mount(fd,&disk)==0);
    contents(&disk,ids[0],"x");
    contents(&disk,ids[8],"");
    CHECK(fs_set_writeback(&fs,0)==0);
    CHECK(fs_mount(fd,&disk)==0);
    contents(&disk,ids[8],"y");
    CHECK(close(fd)==0);
}
static void retention_capacity(const char *name)
{
    FsContext fs;
    int fd=open_image(name,&fs);
    uint64_t id;
    size_t count;
    CHECK(fs_create_file(&fs,1,"big",3,0644,1,1,1,&id)==0);
    size_t length=64*FS_PAYLOAD_SIZE;
    unsigned char *data=malloc(length);
    CHECK(data!=NULL);
    memset(data,'A',length);
    CHECK(fs_write_file(&fs,id,0,data,length,2,&count)==0);
    free(data);
    CHECK(fs_snapshot_create(&fs,"one",3)==0);
    CHECK(fs_write_file(&fs,id,0,(const unsigned char *)"B",1,4,&count)==0);
    CHECK(fs_snapshot_create(&fs,"two",5)==0);
    CHECK(fs_write_file(&fs,id,1,(const unsigned char *)"C",1,6,&count)==0);
    CHECK(close(fd)==0);
}
static void resume_pruned(const char *name)
{
    FsContext fs, disk;
    int fd=open_image(name,&fs);
    uint64_t id, created, expected=fs.next_file_id;
    size_t count;
    CHECK(fs_lookup_path(&fs,"/victim",&id)==0);
    CHECK(fs_set_writeback(&fs,1)==0);
    CHECK(fs_write_file(&fs,id,0,(const unsigned char *)"after",5,20,&count)==0);
    CHECK(fs_set_writeback(&fs,0)==0);
    CHECK(fs_create_file(&fs,1,"resumed",7,0644,1,1,21,&created)==0 && created==expected);
    CHECK(fs_mount(fd,&disk)==0);
    contents(&disk,id,"after");
    CHECK(close(fd)==0);
}
int main(int argc,char **argv)
{
    if (argc==3 && strcmp(argv[1],"--resume")==0) {
        resume_pruned(argv[2]);
        puts("PASS: mutation after pruning and ID watermarks.");
        return 0;
    }
    CHECK(argc==5);
    cache_and_links(argv[1]);
    namespace_and_symlinks(argv[2]);
    pressure(argv[3]);
    retention_capacity(argv[4]);
    puts("PASS: write-back visibility/durability, aliases, unlink handles, rename, rmdir, symlinks and remount.");
    return 0;
}
