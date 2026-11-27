#define _XOPEN_SOURCE 700
#define _POSIX_C_SOURCE 200809L
#include "../include/fs_core.h"
#include "../include/fs_index.h"
#include "../include/fs_store.h"
#include "../include/ubi.h"
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#ifndef TEST_COMMIT
#define TEST_COMMIT "unrecorded"
#endif
typedef struct Report {
    uint64_t checks, requested, reads, programs, erases, corrected, uncorrectable;
    uint64_t transaction, root_slot, root_id, generation;
    size_t inodes, entries, mappings, snapshots, free_pages, reserved_pages;
    uint32_t level, bad, map[FLASH_BLOCK_COUNT];
    uint64_t wear[UBI_PEB_COUNT];
    long rss;
    double ms;
    int status, line, error, hardware;
    char reason[256], image[1024];
} Report;
static FsContext fs;
static int fd=-1, pipe_out=-1;
static char root[128], prefix[512], image[1024], maint[PATH_MAX];
static FILE *events, *trace, *human;
static uint64_t checks, requested, seed=20261128, rng;
static unsigned rounds=200, sequence;
static double started;
static UbiStats baseline;
static const char *case_id;
static struct { int fd, kind, mode, persistent; uint64_t nth, seen; } fault;
enum { INTR=1, SHORT, ZERO, IOERR, TORN };
ssize_t __real_pread(int,void *,size_t,off_t);
ssize_t __real_pwrite(int,const void *,size_t,off_t);
int __real_fsync(int);
static int injected(int descriptor,int kind)
{
    if (fault.fd!=descriptor || fault.kind!=kind) return 0;
    uint64_t n=++fault.seen;
    return n==fault.nth || (fault.persistent && n>=fault.nth) ? fault.mode : 0;
}
ssize_t __wrap_pread(int descriptor,void *buffer,size_t length,off_t offset)
{
    int mode=injected(descriptor,1);
    if (mode==INTR || mode==IOERR) { errno=mode==INTR?EINTR:EIO; return -1; }
    if (mode==ZERO) return 0;
    return __real_pread(descriptor,buffer,mode==SHORT && length>1?length/2:length,offset);
}
ssize_t __wrap_pwrite(int descriptor,const void *buffer,size_t length,off_t offset)
{
    int mode=injected(descriptor,2);
    if (mode==INTR || mode==IOERR) { errno=mode==INTR?EINTR:EIO; return -1; }
    if (mode==ZERO) return 0;
    if (mode==TORN) {
        ssize_t ignored=__real_pwrite(descriptor,buffer,length>17?17:length,offset);
        (void)ignored; errno=EIO; return -1;
    }
    return __real_pwrite(descriptor,buffer,mode==SHORT && length>1?length/2:length,offset);
}
int __wrap_fsync(int descriptor)
{
    int mode=injected(descriptor,3);
    if (mode) { errno=mode==INTR?EINTR:EIO; return -1; }
    return __real_fsync(descriptor);
}
static void arm(int kind,int mode,uint64_t nth,int persistent)
{
    fault.fd=fd; fault.kind=kind; fault.mode=mode;
    fault.nth=nth; fault.seen=0; fault.persistent=persistent;
}
static void disarm(void) { fault.kind=0; }
static double clock_ms(void)
{
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC,&t)==-1) _exit(125);
    return t.tv_sec*1000.0+t.tv_nsec/1000000.0;
}
static void finish(int status,const char *reason,int line,int error)
{
    disarm();
    Report r={0}; UbiStats stats; UbiInfo info; struct rusage usage;
    ubi_get_stats(&stats);
    r.checks=checks; r.requested=requested; r.status=status; r.line=line; r.error=error;
    r.ms=clock_ms()-started;
    r.reads=stats.page_reads-baseline.page_reads;
    r.programs=stats.page_programs-baseline.page_programs;
    r.erases=stats.block_erases-baseline.block_erases;
    r.corrected=stats.corrected_chunks-baseline.corrected_chunks;
    r.uncorrectable=stats.uncorrectable_reads-baseline.uncorrectable_reads;
    r.inodes=fs.inode_count; r.entries=fs.dir_entry_count;
    r.mappings=fs.data_entry_count; r.snapshots=fs.snapshot_count;
    r.transaction=fs.last_transaction_id; r.root_slot=fs.index_slot;
    r.root_id=fs.index_page_id; r.level=fs.index_level;
    for (size_t i=0;i<FLASH_PAGE_COUNT;i++) {
        r.free_pages+=fs.allocator.state[i]==FS_PAGE_FREE;
        r.reserved_pages+=fs.allocator.state[i]==FS_PAGE_RESERVED;
    }
    if (fd>=0 && ubi_get_info(fd,&info)==0) {
        r.hardware=1; r.generation=info.generation; r.bad=info.bad_mask;
        memcpy(r.map,info.mapping,sizeof(r.map)); memcpy(r.wear,info.erase_count,sizeof(r.wear));
    }
    if (getrusage(RUSAGE_SELF,&usage)==0) r.rss=usage.ru_maxrss;
    snprintf(r.reason,sizeof(r.reason),"%s",reason);
    snprintf(r.image,sizeof(r.image),"%s",image);
    if (trace) fflush(trace);
    size_t done=0;
    while (done<sizeof(r)) {
        ssize_t n=write(pipe_out,(unsigned char *)&r+done,sizeof(r)-done);
        if (n>0) done+=(size_t)n;
        else if (n<0 && errno==EINTR) continue;
        else break;
    }
    _exit(status==1?0:1);
}
#define CHECK(x) do { checks++; if (!(x)) finish(0,#x,__LINE__,errno); } while (0)
static uint32_t random32(void)
{
    rng^=rng<<13; rng^=rng>>7; rng^=rng<<17;
    return (uint32_t)(rng>>16);
}
static void fresh(void)
{
    if (fd>=0) { CHECK(fs.writeback==NULL); CHECK(close(fd)==0); }
    CHECK(snprintf(image,sizeof(image),"%s-%03u.img",prefix,sequence++)<(int)sizeof(image));
    fd=open(image,O_RDWR|O_CREAT|O_EXCL|O_CLOEXEC,0600); CHECK(fd>=0);
    CHECK(flash_format(fd)==0);
    Superblock sb={FS_MAGIC,FORMAT_VERSION,FLASH_PAGE_SIZE,FLASH_PAGES_PER_BLOCK,
                   FLASH_BLOCK_COUNT,FLASH_IMAGE_SIZE};
    unsigned char page[FLASH_PAGE_SIZE];
    CHECK(fs_encode_superblock(&sb,page)==0 && flash_program_page(fd,0,page)==0);
    CHECK(fs_context_init_fresh(fd,&fs,1000,1000,1)==0);
}
static uint64_t create(uint64_t parent,const char *name)
{
    uint64_t id;
    CHECK(fs_create_file(&fs,parent,name,strlen(name),0644,1000,1000,2,&id)==0);
    return id;
}
static uint64_t directory(uint64_t parent,const char *name)
{
    uint64_t id;
    CHECK(fs_mkdir(&fs,parent,name,strlen(name),0755,1000,1000,2,&id)==0);
    return id;
}
static void put(uint64_t id,uint64_t offset,const void *buffer,size_t length)
{
    size_t count;
    CHECK(fs_write_file(&fs,id,offset,buffer,length,3,&count)==0 && count==length);
    requested+=length;
}
static void equal(const FsContext *view,uint64_t id,const void *expected,size_t length)
{
    unsigned char buffer[FS_PAYLOAD_SIZE]; FsInode inode;
    CHECK(fs_stat(view,id,&inode)==0 && inode.size==length);
    for (size_t offset=0;offset<length;) {
        size_t n=length-offset, count;
        if (n>sizeof(buffer)) n=sizeof(buffer);
        CHECK(fs_read_file(view,id,offset,buffer,n,&count)==0 && count==n);
        if (memcmp(buffer,(const unsigned char *)expected+offset,n)!=0) {
            char why[256]; snprintf(why,sizeof(why),"Content mismatch: inode=%" PRIu64 " offset=%zu",id,offset);
            finish(0,why,__LINE__,EIO);
        }
        checks++; offset+=n;
    }
    size_t count=99;
    CHECK(fs_read_file(view,id,length,buffer,1,&count)==0 && count==0);
}
static void remount(void)
{
    CHECK(fs.writeback==NULL);
    CHECK(fs_mount(fd,&fs)==0);
}
static unsigned char *capture(size_t *length)
{
    struct stat st; CHECK(fstat(fd,&st)==0 && st.st_size>0);
    *length=(size_t)st.st_size;
    unsigned char *data=malloc(*length); CHECK(data!=NULL);
    size_t done=0;
    while (done<*length) {
        ssize_t n=pread(fd,data+done,*length-done,(off_t)done);
        if (n<0 && errno==EINTR) continue;
        CHECK(n>0); done+=(size_t)n;
    }
    return data;
}
static void unchanged(const unsigned char *before,size_t length)
{
    size_t n; unsigned char *after=capture(&n);
    CHECK(n==length && memcmp(before,after,n)==0); free(after);
}
static void clone_image(const unsigned char *data,size_t length)
{
    if (fd>=0) CHECK(close(fd)==0);
    CHECK(snprintf(image,sizeof(image),"%s-%03u.img",prefix,sequence++)<(int)sizeof(image));
    fd=open(image,O_RDWR|O_CREAT|O_EXCL|O_CLOEXEC,0600); CHECK(fd>=0);
    size_t done=0;
    while (done<length) {
        ssize_t n=write(fd,data+done,length-done);
        if (n<0 && errno==EINTR) continue;
        CHECK(n>0); done+=(size_t)n;
    }
    CHECK(fsync(fd)==0 && fs_mount(fd,&fs)==0);
}
static int maintenance(const char *operation,const char *source,const char *destination)
{
    fflush(trace);
    pid_t pid=fork(); CHECK(pid>=0);
    if (pid==0) {
        if (dup2(fileno(trace),STDOUT_FILENO)==-1 || dup2(fileno(trace),STDERR_FILENO)==-1) _exit(126);
        execl(maint,maint,operation,source,destination,(char *)NULL); _exit(127);
    }
    int status;
    while (waitpid(pid,&status,0)==-1) CHECK(errno==EINTR);
    return WIFEXITED(status)?WEXITSTATUS(status):128;
}
static void prune(void)
{
    CHECK(fs_set_writeback(&fs,0)==0);
    size_t length; unsigned char *before=capture(&length);
    uint64_t next_file=fs.next_file_id, next_page=fs.next_page_id;
    char output[1024];
    CHECK(snprintf(output,sizeof(output),"%s-%03u-pruned.img",prefix,sequence++)<(int)sizeof(output));
    CHECK(maintenance("prune",image,output)==0); unchanged(before,length); free(before);
    char old[1024]; strcpy(old,image);
    CHECK(close(fd)==0); strcpy(image,output);
    fd=open(image,O_RDWR|O_CLOEXEC); CHECK(fd>=0 && fs_mount(fd,&fs)==0);
    CHECK(fs.next_file_id==next_file && fs.next_page_id>=next_page);
    CHECK(unlink(old)==0);
}
static void encoding(void)
{
    unsigned char b[FLASH_PAGE_SIZE];
    uint64_t values[]={0,1,UINT32_MAX,UINT64_C(0xFEDCBA9876543210),UINT64_MAX};
    for (size_t i=0;i<sizeof(values)/sizeof(values[0]);i++) {
        fs_put_u64_le(b,values[i]); CHECK(fs_get_u64_le(b)==values[i]);
        fs_put_u32_le(b,(uint32_t)values[i]); CHECK(fs_get_u32_le(b)==(uint32_t)values[i]);
        fs_put_u16_le(b,(uint16_t)values[i]); CHECK(fs_get_u16_le(b)==(uint16_t)values[i]);
    }
    CHECK(fs_crc32((const unsigned char *)"123456789",9)==UINT32_C(0xCBF43926));
    PageHeader h={0}, decoded;
    h.magic=PH_MAGIC; h.format_version=FORMAT_VERSION; h.record_kind=RECORD_KIND_FILE_DATA;
    h.page_id=99; h.data_slot=40; h.file_id=2; h.file_version=7; h.transaction_id=8;
    h.payload_length=FS_PAYLOAD_SIZE;
    CHECK(fs_encode_page_header(&h,b)==0 && fs_decode_page_header(b,&decoded)==0);
    CHECK(decoded.file_version==7 && decoded.page_id==99 && decoded.payload_length==FS_PAYLOAD_SIZE);
    b[31]^=1; CHECK(fs_decode_page_header(b,&decoded)==-1 && errno==EBADMSG);
    h.payload_length=FS_PAYLOAD_SIZE+1; CHECK(fs_encode_page_header(&h,b)==-1);
}
static void flash_rules(void)
{
    unsigned char page[FLASH_PAGE_SIZE], back[FLASH_PAGE_SIZE], original[FLASH_PAGE_SIZE];
    size_t slot=(FLASH_BLOCK_COUNT-1)*FLASH_PAGES_PER_BLOCK;
    CHECK(flash_read_page(fd,0,original)==0);
    memset(page,0xFF,sizeof(page));
    CHECK(flash_program_page(fd,slot,page)==0);
    CHECK(flash_program_page(fd,slot,page)==-1 && errno==EBUSY);
    CHECK(flash_erase_block(fd,FLASH_BLOCK_COUNT-1)==0);
    memset(page,0xA5,sizeof(page)); CHECK(flash_program_page(fd,slot,page)==0);
    CHECK(flash_read_page(fd,slot,back)==0 && memcmp(page,back,sizeof(page))==0);
    CHECK(flash_read_page(fd,FLASH_PAGE_COUNT,back)==-1 && errno==EINVAL);
    CHECK(flash_read_page(-1,0,back)==-1 && errno==EBADF);
    CHECK(flash_read_page(fd,0,NULL)==-1 && errno==EINVAL);
    CHECK(flash_erase_block(fd,FLASH_BLOCK_COUNT)==-1 && errno==EINVAL);
    CHECK(flash_erase_block(fd,FLASH_BLOCK_COUNT-1)==0);
    CHECK(flash_read_page(fd,0,back)==0 && memcmp(original,back,sizeof(back))==0);
    memset(page,0xFF,sizeof(page));
    for (size_t i=0;i<FLASH_PAGES_PER_BLOCK;i++)
        CHECK(flash_read_page(fd,slot+i,back)==0 && memcmp(page,back,sizeof(page))==0);
}
static void data_boundaries(void)
{
    size_t limit=3*FS_PAYLOAD_SIZE+9;
    unsigned char *model=malloc(limit), *patch=malloc(limit); CHECK(model && patch);
    for (size_t i=0;i<limit;i++) model[i]=(unsigned char)(i*37U);
    memset(patch,0xFF,limit);
    uint64_t id=create(1,"data"); put(id,0,model,limit);
    size_t positions[]={0,1,4031,4032,4033,8063,8064,8065};
    for (size_t i=0;i<sizeof(positions)/sizeof(positions[0]);i++) {
        size_t offset=positions[i]; put(id,offset,patch,5); memcpy(model+offset,patch,5);
        equal(&fs,id,model,limit);
    }
    CHECK(fs_truncate_file(&fs,id,4031,4)==0);
    CHECK(fs_truncate_file(&fs,id,limit,5)==0); memset(model+4031,0,limit-4031);
    equal(&fs,id,model,limit); remount(); equal(&fs,id,model,limit);
    size_t count=88;
    CHECK(fs_write_file(&fs,id,UINT64_MAX,NULL,0,6,&count)==0 && count==0);
    CHECK(fs_write_file(&fs,id,UINT64_MAX,patch,2,6,&count)==-1 && errno==EOVERFLOW);
    free(model); free(patch);
}
static void namespace_links(void)
{
    uint64_t left=directory(1,"left"), right=directory(1,"right"), id=create(left,"file"), found;
    put(id,0,"hello",5); CHECK(fs_link(&fs,id,right,"alias",4)==0);
    FsInode st; CHECK(fs_stat(&fs,id,&st)==0 && st.link_count==2);
    CHECK(fs_rename(&fs,left,"file",right,"alias",5)==0);
    CHECK(fs_lookup_path(&fs,"/left/file",&found)==0 && found==id);
    CHECK(fs_unlink(&fs,left,"file",6)==0);
    CHECK(fs_lookup_path(&fs,"/right/alias",&found)==0 && found==id);
    CHECK(fs_unlink(&fs,right,"alias",7)==0);
    put(id,1,"A",1); equal(&fs,id,"hAllo",5);
    CHECK(fs_stat(&fs,id,&st)==0 && st.link_count==0);
    uint64_t sub=directory(left,"sub"), victim=directory(right,"victim"); (void)victim;
    CHECK(fs_rename(&fs,left,"sub",sub,"cycle",8)==-1 && errno==EINVAL);
    CHECK(fs_rename(&fs,left,"sub",right,"victim",9)==0);
    CHECK(fs_stat(&fs,left,&st)==0 && st.link_count==2);
    CHECK(fs_stat(&fs,right,&st)==0 && st.link_count==3);
    CHECK(fs_rmdir(&fs,1,"right",10)==-1 && errno==ENOTEMPTY);
    CHECK(fs_unlink(&fs,right,"victim",10)==-1 && errno==EISDIR);
    CHECK(fs_rmdir(&fs,right,"victim",11)==0 && fs_rmdir(&fs,1,"right",12)==0);
    remount(); CHECK(fs_lookup_path(&fs,"/right",&found)==-1 && errno==ENOENT);
}
static void symlinks(void)
{
    uint64_t dir=directory(1,"dir"), id=create(dir,"file"), rel, abs, loop, found;
    put(id,0,"target",6);
    CHECK(fs_symlink(&fs,dir,"up","../dir/file",1,1,4,&rel)==0);
    CHECK(fs_symlink(&fs,1,"absolute","/dir/up",1,1,4,&abs)==0);
    CHECK(fs_lookup_path(&fs,"//dir/./up",&found)==0 && found==id);
    CHECK(fs_lookup_path(&fs,"/absolute",&found)==0 && found==id);
    CHECK(fs_lookup_path_follow(&fs,"/absolute",0,&found)==0 && found==abs);
    CHECK(fs_link(&fs,dir,1,"forbidden",5)==-1 && errno==EPERM);
    char target[64]={0}; size_t count;
    CHECK(fs_readlink(&fs,rel,target,sizeof(target),&count)==0);
    CHECK(count==11 && memcmp(target,"../dir/file",11)==0);
    CHECK(fs_symlink(&fs,1,"loop","loop",1,1,6,&loop)==0);
    CHECK(fs_lookup_path(&fs,"/loop",&found)==-1 && errno==ELOOP);
    CHECK(fs_lookup_path(&fs,"/absolute/",&found)==-1 && errno==ENOTDIR);
    CHECK(fs_unlink(&fs,dir,"file",7)==0);
    CHECK(fs_lookup_path(&fs,"/absolute",&found)==-1 && errno==ENOENT);
    remount(); CHECK(fs_readlink(&fs,rel,target,2,&count)==0 && count==2);
}
static void cache_visibility(void)
{
    uint64_t id=create(1,"hot"); put(id,0,"AAAA",4);
    FsInode old; CHECK(fs_stat(&fs,id,&old)==0);
    CHECK(fs_set_writeback(&fs,1)==0);
    UbiStats before,after; ubi_get_stats(&before);
    put(id,0,"BBBB",4); put(id,1,"xy",2); equal(&fs,id,"BxyB",4);
    FsContext disk; CHECK(fs_mount(fd,&disk)==0); equal(&disk,id,"AAAA",4);
    FsInode st; CHECK(fs_stat(&fs,id,&st)==0 && st.file_version==old.file_version);
    ubi_get_stats(&after); CHECK(after.page_programs==before.page_programs);
    CHECK(fs_sync(&fs)==0); CHECK(fs_mount(fd,&disk)==0); equal(&disk,id,"BxyB",4);
    CHECK(fs_stat(&fs,id,&st)==0 && st.file_version==old.file_version+1);
    put(id,0,"LAST",4); CHECK(fs_snapshot_create(&fs,"barrier",4)==0);
    CHECK(fs_open_snapshot(fd,"barrier",&disk)==0); equal(&disk,id,"LAST",4);
    CHECK(fs_set_writeback(&fs,0)==0); remount(); equal(&fs,id,"LAST",4);
}
static void cache_pressure(void)
{
    uint64_t ids[9]; char name[16];
    for (unsigned i=0;i<9;i++) { snprintf(name,sizeof(name),"f%u",i); ids[i]=create(1,name); }
    CHECK(fs_set_writeback(&fs,1)==0);
    UbiStats before,after; ubi_get_stats(&before);
    for (unsigned i=0;i<8;i++) put(ids[i],0,"x",1);
    ubi_get_stats(&after); CHECK(after.page_programs==before.page_programs);
    put(ids[8],0,"y",1); ubi_get_stats(&after); CHECK(after.page_programs>before.page_programs);
    FsContext disk; CHECK(fs_mount(fd,&disk)==0);
    equal(&disk,ids[0],"x",1); equal(&disk,ids[8],"",0); equal(&fs,ids[8],"y",1);
    CHECK(fs_set_writeback(&fs,0)==0); remount(); equal(&fs,ids[8],"y",1);
}
static void cache_comparison(void)
{
    uint64_t id=create(1,"hot"); put(id,0,"AAAA",4);
    UbiStats a,b; ubi_get_stats(&a); double begin=clock_ms();
    for (unsigned i=0;i<32;i++) { unsigned char v=(unsigned char)i; put(id,1,&v,1); }
    double synchronous=clock_ms()-begin; ubi_get_stats(&b); uint64_t sync_programs=b.page_programs-a.page_programs;
    fresh(); id=create(1,"hot"); put(id,0,"AAAA",4); CHECK(fs_set_writeback(&fs,1)==0);
    ubi_get_stats(&a); begin=clock_ms();
    for (unsigned i=0;i<32;i++) { unsigned char v=(unsigned char)i; put(id,1,&v,1); }
    double enqueue=clock_ms()-begin; begin=clock_ms(); CHECK(fs_sync(&fs)==0);
    double flush=clock_ms()-begin; ubi_get_stats(&b);
    CHECK(b.page_programs-a.page_programs<sync_programs);
    unsigned char expected[]={'A',31,'A','A'}; equal(&fs,id,expected,4);
    fprintf(events,"{\"event\":\"comparison\",\"case\":\"CACHE-BENCH\",\"sync_programs\":%" PRIu64 ",\"buffered_programs\":%" PRIu64 ",\"sync_ms\":%.3f,\"enqueue_ms\":%.3f,\"flush_ms\":%.3f}\n",
            sync_programs,b.page_programs-a.page_programs,synchronous,enqueue,flush); fflush(events);
    CHECK(fs_set_writeback(&fs,0)==0);
}
static void index_wandering(void)
{
    size_t length=5*FS_PAYLOAD_SIZE; unsigned char *data=malloc(length); CHECK(data);
    memset(data,'A',length); uint64_t id=create(1,"tree"); put(id,0,data,length);
    FsDataEntry before[5],after; uint64_t root_id=fs.index_page_id, root_slot=fs.index_slot;
    for (unsigned i=0;i<5;i++) CHECK(fs_index_lookup(&fs,id,i,&before[i])==0);
    put(id,10,"B",1); data[10]='B';
    CHECK(fs.index_page_id!=root_id && fs.index_slot!=root_slot);
    for (unsigned i=0;i<5;i++) {
        CHECK(fs_index_lookup(&fs,id,i,&after)==0);
        CHECK(i==0?after.page_id!=before[i].page_id:after.page_id==before[i].page_id);
    }
    CHECK(fs_index_dump(&fs,trace)==0); remount(); equal(&fs,id,data,length); free(data);
}
static void inode_capacity(void)
{
    char name[24];
    for (unsigned i=1;i<FS_MAX_INODES;i++) { snprintf(name,sizeof(name),"f%u",i); (void)create(1,name); }
    CHECK(fs.inode_count==FS_MAX_INODES);
    size_t length; unsigned char *before=capture(&length); uint64_t id;
    CHECK(fs_create_file(&fs,1,"overflow",8,0644,1,1,4,&id)==-1 && errno==ENOSPC);
    unchanged(before,length); free(before); remount(); CHECK(fs.inode_count==FS_MAX_INODES);
}
static void directory_capacity(void)
{
    uint64_t id=create(1,"master"); char name[24];
    for (unsigned i=1;i<FS_MAX_DIR_ENTRIES;i++) {
        snprintf(name,sizeof(name),"link%u",i); CHECK(fs_link(&fs,id,1,name,4)==0);
        if (i%8==0) prune();
    }
    FsInode st; CHECK(fs_stat(&fs,id,&st)==0 && st.link_count==FS_MAX_DIR_ENTRIES);
    CHECK(fs.dir_entry_count==FS_MAX_DIR_ENTRIES);
    CHECK(fs_link(&fs,id,1,"overflow",5)==-1 && errno==ENOSPC);
    remount(); CHECK(fs.dir_entry_count==FS_MAX_DIR_ENTRIES);
}
static void mapping_capacity(void)
{
    size_t length=64*FS_PAYLOAD_SIZE; unsigned char *data=calloc(1,length); CHECK(data);
    uint64_t id=create(1,"large"); put(id,0,data,length);
    for (unsigned i=0;i<3;i++) { char name[16]; snprintf(name,sizeof(name),"alias%u",i); CHECK(fs_link(&fs,id,1,name,4)==0); }
    CHECK(fs.data_entry_count==FS_MAX_DATA_ENTRIES);
    CHECK(fs_link(&fs,id,1,"overflow",5)==-1 && errno==ENOSPC);
    remount(); equal(&fs,id,data,length); free(data);
    uint64_t found; CHECK(fs_lookup_path(&fs,"/overflow",&found)==-1 && errno==ENOENT);
}
static void snapshot_capacity(void)
{
    char name[24];
    for (unsigned i=0;i<FS_MAX_SNAPSHOTS;i++) { snprintf(name,sizeof(name),"s%u",i); CHECK(fs_snapshot_create(&fs,name,4)==0); }
    CHECK(fs_snapshot_create(&fs,"overflow",5)==-1 && errno==ENOSPC);
    CHECK(fs_snapshot_create(&fs,"s0",5)==-1 && errno==EEXIST);
    remount(); CHECK(fs.snapshot_count==FS_MAX_SNAPSHOTS);
    FsContext view; CHECK(fs_open_snapshot(fd,"s0",&view)==0);
    uint64_t id; CHECK(fs_create_file(&view,1,"bad",3,0644,1,1,6,&id)==-1 && errno==EROFS);
}
static void volume_capacity(void)
{
    uint64_t id=create(1,"full"); unsigned char last=0; put(id,0,&last,1);
    int exhausted=0;
    for (unsigned i=1;i<FLASH_PAGE_COUNT;i++) {
        unsigned char value=(unsigned char)i; size_t count;
        int result=fs_write_file(&fs,id,0,&value,1,4,&count);
        if (result==-1) { CHECK(errno==ENOSPC); exhausted=1; break; }
        CHECK(count==1); requested++; last=value;
    }
    CHECK(exhausted); remount(); equal(&fs,id,&last,1);
}
static void hardware(void)
{
    uint64_t id=create(1,"ecc"); put(id,0,"payload",7);
    FsInode st; CHECK(fs_stat(&fs,id,&st)==0); size_t index;
    CHECK(fs_find_data_entry(&fs,id,st.file_version,0,&index)==0);
    size_t slot=fs.data_entries[index].header_slot, leb=slot/FLASH_PAGES_PER_BLOCK, within=slot%FLASH_PAGES_PER_BLOCK;
    UbiInfo info; CHECK(ubi_get_info(fd,&info)==0); size_t peb=info.mapping[leb];
    UbiStats a,b; ubi_get_stats(&a);
    CHECK(ubi_flip_bit(fd,peb,within,PAGE_HEADER_ENCODED_SIZE,0)==0); equal(&fs,id,"payload",7);
    ubi_get_stats(&b); CHECK(b.corrected_chunks>a.corrected_chunks);
    CHECK(ubi_flip_bit(fd,peb,within,PAGE_HEADER_ENCODED_SIZE,1)==0);
    unsigned char data[8]; size_t count; CHECK(fs_read_file(&fs,id,0,data,7,&count)==-1 && errno==EBADMSG);
    FsContext damaged; CHECK(fs_mount(fd,&damaged)==-1);
    CHECK(ubi_flip_bit(fd,peb,within,PAGE_HEADER_ENCODED_SIZE,0)==0);
    CHECK(ubi_flip_bit(fd,peb,within,PAGE_HEADER_ENCODED_SIZE,1)==0); remount();
    CHECK(ubi_scrub(fd,leb)==0 && ubi_get_info(fd,&info)==0 && info.mapping[leb]!=peb);
    peb=info.mapping[leb]; CHECK(ubi_mark_bad(fd,peb)==0);
    CHECK(ubi_get_info(fd,&info)==0 && (info.bad_mask&(UINT32_C(1)<<peb)));
    for (unsigned i=0;i<60;i++) CHECK(flash_erase_block(fd,FLASH_BLOCK_COUNT-1)==0);
    CHECK(ubi_get_info(fd,&info)==0);
    uint64_t minimum=UINT64_MAX,maximum=0; uint32_t used=info.bad_mask|3U;
    for (unsigned i=0;i<FLASH_BLOCK_COUNT;i++) used|=UINT32_C(1)<<info.mapping[i];
    for (unsigned i=UBI_META_BLOCKS;i<UBI_PEB_COUNT;i++) if (!(info.bad_mask&(UINT32_C(1)<<i))) {
        if (info.erase_count[i]<minimum) minimum=info.erase_count[i];
        if (info.erase_count[i]>maximum) maximum=info.erase_count[i];
        if (!(used&(UINT32_C(1)<<i))) CHECK(ubi_mark_bad(fd,i)==0);
    }
    CHECK(maximum-minimum<=6);
    CHECK(ubi_mark_bad(fd,info.mapping[leb])==-1 && errno==ENOSPC);
    remount(); equal(&fs,id,"payload",7);
}
static void retention(void)
{
    uint64_t id=create(1,"file"); put(id,0,"old",3);
    CHECK(fs_link(&fs,id,1,"alias",4)==0);
    CHECK(fs_snapshot_create(&fs,"old",5)==0);
    put(id,0,"new",3); CHECK(fs_unlink(&fs,1,"alias",6)==0);
    uint64_t orphan=create(1,"orphan"); CHECK(fs_unlink(&fs,1,"orphan",7)==0);
    prune(); equal(&fs,id,"new",3);
    size_t index; CHECK(fs_find_inode(&fs,orphan,&index)==-1 && errno==ENOENT);
    FsContext view; CHECK(fs_open_snapshot(fd,"old",&view)==0); equal(&view,id,"old",3);
    uint64_t alias; CHECK(fs_lookup_path(&view,"/alias",&alias)==0 && alias==id);
    CHECK(fs_open_version(fd,id,1,&view)==-1 && errno==ENOENT);
    size_t length; unsigned char *before=capture(&length);
    char backup[1024],restored[1024],gc[1024];
    snprintf(backup,sizeof(backup),"%s-backup.img",prefix);
    snprintf(restored,sizeof(restored),"%s-restored.img",prefix);
    snprintf(gc,sizeof(gc),"%s-gc.img",prefix);
    CHECK(maintenance("backup",image,backup)==0 && maintenance("restore",backup,restored)==0);
    CHECK(maintenance("backup",image,backup)!=0); unchanged(before,length);
    int other=open(restored,O_RDONLY|O_CLOEXEC); CHECK(other>=0);
    unsigned char *bytes=malloc(length); CHECK(bytes);
    size_t done=0; while (done<length) { ssize_t n=pread(other,bytes+done,length-done,(off_t)done); CHECK(n>0); done+=(size_t)n; }
    CHECK(memcmp(before,bytes,length)==0); free(bytes); free(before); CHECK(close(other)==0);
    CHECK(maintenance("gc",image,gc)==0);
    other=open(gc,O_RDONLY|O_CLOEXEC); CHECK(other>=0 && fs_mount(other,&view)==0); equal(&view,id,"new",3);
    CHECK(fs_open_snapshot(other,"old",&view)==0); equal(&view,id,"old",3); CHECK(close(other)==0);
}
static void retention_exhaustion(void)
{
    size_t length=64*FS_PAYLOAD_SIZE; unsigned char *data=malloc(length); CHECK(data);
    memset(data,'A',length); uint64_t id=create(1,"large"); put(id,0,data,length);
    CHECK(fs_snapshot_create(&fs,"one",4)==0); put(id,0,"B",1);
    CHECK(fs_snapshot_create(&fs,"two",5)==0); put(id,1,"C",1); data[0]='B'; data[1]='C';
    size_t bytes; unsigned char *before=capture(&bytes); char output[1024];
    snprintf(output,sizeof(output),"%s-cannot-fit.img",prefix);
    CHECK(maintenance("prune",image,output)!=0);
    CHECK(access(output,F_OK)==-1 && errno==ENOENT); unchanged(before,bytes);
    free(before); remount(); equal(&fs,id,data,length); free(data);
}
int fs_raw_write_file(FsContext *,uint64_t,uint64_t,const unsigned char *,size_t,uint64_t,size_t *);
static void uncommitted_tail(void)
{
    uint64_t id=create(1,"stable"); put(id,0,"old",3);
    uint64_t next=fs.next_page_id; FsContext pending=fs; size_t count;
    CHECK(fs_raw_write_file(&pending,id,0,(const unsigned char *)"new",3,4,&count)==0 && count==3);
    CHECK(fsync(fd)==0); remount(); equal(&fs,id,"old",3); CHECK(fs.next_page_id>next);
    put(id,0,"yes",3); remount(); equal(&fs,id,"yes",3);
}
static void io_retries(void)
{
    uint64_t id=create(1,"retry"); put(id,0,"AAAA",4);
    arm(2,INTR,1,0); put(id,0,"BBBB",4); disarm(); equal(&fs,id,"BBBB",4);
    arm(2,SHORT,1,0); put(id,0,"CCCC",4); disarm(); equal(&fs,id,"CCCC",4);
    arm(1,INTR,1,0); equal(&fs,id,"CCCC",4); disarm();
    arm(1,SHORT,1,0); equal(&fs,id,"CCCC",4); disarm();
    arm(3,INTR,1,0); CHECK(fs_sync(&fs)==0); disarm();
    unsigned char b[4]; size_t n;
    arm(1,ZERO,1,0); CHECK(fs_read_file(&fs,id,0,b,sizeof(b),&n)==-1 && errno==EIO); disarm();
    remount(); equal(&fs,id,"CCCC",4);
}
static void transaction_failures(void)
{
    size_t length; unsigned char *golden=capture(&length); uint64_t id;
    arm(2,0,UINT64_MAX,0); CHECK(fs_create_file(&fs,1,"atomic",6,0644,1000,1000,4,&id)==0);
    uint64_t writes=fault.seen; disarm(); clone_image(golden,length);
    arm(3,0,UINT64_MAX,0); CHECK(fs_create_file(&fs,1,"atomic",6,0644,1000,1000,4,&id)==0);
    uint64_t syncs=fault.seen; disarm(); CHECK(writes>0 && syncs>0);
    for (unsigned kind=0;kind<3;kind++) {
        uint64_t calls=kind==2?syncs:writes;
        for (uint64_t nth=1;nth<=calls;nth++) {
            clone_image(golden,length);
            arm(kind==2?3:2,kind==1?TORN:IOERR,nth,1);
            int result=fs_create_file(&fs,1,"atomic",6,0644,1000,1000,4,&id);
            int saved=errno; disarm();
            fprintf(trace,"fault kind=%u call=%" PRIu64 " result=%d errno=%d\n",kind,nth,result,saved);
            FsContext recovered; CHECK(fs_mount(fd,&recovered)==0);
            uint64_t found; int present=fs_lookup_path(&recovered,"/atomic",&found)==0;
            if (!present) CHECK(errno==ENOENT);
            if (result==0) CHECK(present);
            CHECK(recovered.inode_count==(size_t)(present?2:1));
            CHECK(recovered.dir_entry_count==(size_t)(present?1:0));
            FsInode st; CHECK(fs_stat(&recovered,1,&st)==0 && st.file_version==(uint64_t)(present?2:1));
            if (present) {
                CHECK(fs_stat(&recovered,found,&st)==0 && st.type==FS_TYPE_REGULAR);
                CHECK(st.size==0 && st.link_count==1 && st.file_version==1 && st.uid==1000);
            }
            fs=recovered;
        }
    }
    free(golden);
}
typedef struct Model { uint64_t id; size_t size; unsigned char bytes[8192]; } Model;
static int names[8];
static Model objects[8];
static unsigned links_to(unsigned object)
{
    unsigned n=0; for (unsigned i=0;i<8;i++) n+=names[i]==(int)object; return n;
}
static void verify_model(void)
{
    unsigned expected=0; char name[16];
    for (unsigned i=0;i<8;i++) {
        snprintf(name,sizeof(name),"n%u",i); uint64_t found;
        int result=fs_lookup_child(&fs,1,name,strlen(name),&found);
        if (names[i]<0) { CHECK(result==-1 && errno==ENOENT); continue; }
        Model *m=&objects[names[i]]; expected++;
        CHECK(result==0 && found==m->id); equal(&fs,m->id,m->bytes,m->size);
        FsInode st; CHECK(fs_stat(&fs,m->id,&st)==0 && st.link_count==links_to((unsigned)names[i]));
    }
    CHECK(fs.dir_entry_count==expected);
    size_t cursor=0, count=0; FsDirEntry entry; int result;
    while ((result=fs_readdir(&fs,1,&cursor,&entry))==1) {
        unsigned match=8;
        for (unsigned i=0;i<8;i++) { snprintf(name,sizeof(name),"n%u",i); if (!strcmp(entry.name,name)) match=i; }
        CHECK(match<8 && names[match]>=0 && entry.target_id==objects[names[match]].id); count++;
    }
    CHECK(result==0 && count==expected);
}
static void randomized(void)
{
    for (unsigned i=0;i<8;i++) names[i]=-1;
    CHECK(fs_set_writeback(&fs,1)==0);
    for (unsigned step=0;step<rounds;step++) {
        unsigned a=random32()%8, b=random32()%8, operation=random32()%6;
        char from[16],to[16]; snprintf(from,sizeof(from),"n%u",a); snprintf(to,sizeof(to),"n%u",b);
        fprintf(trace,"step=%u op=%u from=%s to=%s\n",step,operation,from,to); fflush(trace);
        if (names[a]<0) {
            unsigned object=0; while (object<8 && links_to(object)) object++;
            CHECK(object<8); memset(&objects[object],0,sizeof(objects[object]));
            objects[object].id=create(1,from); names[a]=(int)object;
        } else {
            int object=names[a]; Model *m=&objects[object];
            if (operation==0) {
                size_t offset=random32()%8000, length=1+random32()%128; unsigned char data[128];
                for (size_t j=0;j<length;j++) data[j]=(unsigned char)random32();
                fprintf(trace,"write offset=%zu length=%zu crc=%08" PRIx32 "\n",offset,length,fs_crc32(data,length));
                put(m->id,offset,data,length);
                if (offset>m->size) memset(m->bytes+m->size,0,offset-m->size);
                memcpy(m->bytes+offset,data,length); if (offset+length>m->size) m->size=offset+length;
            } else if (operation==1) {
                size_t length=random32()%8193; fprintf(trace,"truncate size=%zu\n",length);
                CHECK(fs_truncate_file(&fs,m->id,length,4)==0);
                if (length>m->size) memset(m->bytes+m->size,0,length-m->size);
                m->size=length;
            } else if (operation==2) {
                int result=fs_link(&fs,m->id,1,to,4);
                if (names[b]>=0) CHECK(result==-1 && errno==EEXIST);
                else { CHECK(result==0); names[b]=object; }
            } else if (operation==3) {
                CHECK(fs_unlink(&fs,1,from,4)==0); names[a]=-1;
            } else if (operation==4) {
                CHECK(fs_rename(&fs,1,from,1,to,4)==0);
                if (names[b]!=object) { names[b]=object; names[a]=-1; }
            } else equal(&fs,m->id,m->bytes,m->size);
        }
        verify_model(); CHECK(fs_sync(&fs)==0);
        if ((step+1)%8==0) { prune(); CHECK(fs_set_writeback(&fs,1)==0); verify_model(); }
        else if ((step+1)%4==0) { CHECK(fs_set_writeback(&fs,0)==0); remount(); verify_model(); CHECK(fs_set_writeback(&fs,1)==0); }
        if ((step+1)%16==0) {
            fprintf(events,"{\"event\":\"progress\",\"case\":\"MODEL\",\"operations\":%u,\"total\":%u}\n",step+1,rounds); fflush(events);
        }
    }
    CHECK(fs_set_writeback(&fs,0)==0); remount(); verify_model();
}
typedef struct Case { const char *id,*name; void (*run)(void); int needs_maint; } Case;
static const Case cases[]={
    {"FORMAT","Serialization and CRC boundaries",encoding,0},
    {"FLASH","Page programming and erase rules",flash_rules,0},
    {"DATA","Binary data, page boundaries and truncation",data_boundaries,0},
    {"NAMESPACE","Hard links, rename, rmdir and unlinked handles",namespace_links,0},
    {"SYMLINK","Relative, absolute, dangling and cyclic symlinks",symlinks,0},
    {"CACHE","Buffered visibility and synchronization",cache_visibility,0},
    {"PRESSURE","Ninth dirty file forces write-back",cache_pressure,0},
    {"CACHE-BENCH","Synchronous versus buffered programming",cache_comparison,0},
    {"INDEX","Changed data and wandering index root",index_wandering,0},
    {"INODES","Inode table exhaustion",inode_capacity,0},
    {"DIRENTS","Directory entry exhaustion",directory_capacity,1},
    {"MAPPINGS","Versioned mapping table exhaustion",mapping_capacity,0},
    {"SNAPSHOTS","Snapshot capacity and read-only views",snapshot_capacity,0},
    {"VOLUME","Logical volume exhaustion and recovery",volume_capacity,0},
    {"HARDWARE","ECC, relocation, wear and spare exhaustion",hardware,0},
    {"RETENTION","Snapshots, pruning, backup, restore and GC",retention,1},
    {"PRUNE-FULL","Retained snapshots cannot fit",retention_exhaustion,1},
    {"JOURNAL","Uncommitted records are ignored",uncommitted_tail,0},
    {"IO-RETRY","Interrupted and partial I/O",io_retries,0},
    {"IO-FAIL","Failure at every create write/sync boundary",transaction_failures,0},
    {"MODEL","Seeded data and namespace reference model",randomized,1}
};
static void invariants(void)
{
    CHECK(fs.writeback==NULL && !fs.recovery_required);
    CHECK(fs.inode_count<=FS_MAX_INODES && fs.dir_entry_count<=FS_MAX_DIR_ENTRIES && fs.data_entry_count<=FS_MAX_DATA_ENTRIES);
    size_t references[FS_MAX_INODES]={0}, children[FS_MAX_INODES]={0};
    for (size_t i=0;i<FLASH_PAGE_COUNT;i++) CHECK(fs.allocator.state[i]!=FS_PAGE_RESERVED);
    for (size_t i=0;i<fs.dir_entry_count;i++) {
        const FsDirEntry *entry=&fs.dir_entries[i].entry; size_t parent,target,index;
        CHECK(fs_find_inode(&fs,entry->parent_id,&parent)==0 && fs_find_inode(&fs,entry->target_id,&target)==0);
        CHECK(fs.inodes[parent].inode.type==FS_TYPE_DIRECTORY && fs.inodes[target].inode.link_count>0);
        CHECK(fs_find_dir_entry(&fs,entry->parent_id,entry->name,entry->name_length,&index)==0 && index==i);
        references[target]++; children[parent]+=fs.inodes[target].inode.type==FS_TYPE_DIRECTORY;
    }
    for (size_t i=0;i<fs.inode_count;i++) {
        const FsInode *inode=&fs.inodes[i].inode;
        for (size_t j=0;j<i;j++) CHECK(fs.inodes[j].inode.file_id!=inode->file_id);
        if (inode->type==FS_TYPE_DIRECTORY) {
            if (inode->link_count) {
                CHECK(inode->link_count==2+children[i]);
                CHECK(references[i]==(size_t)(inode->file_id==1?0:1));
            } else CHECK(references[i]==0 && children[i]==0);
        } else {
            CHECK(inode->link_count==references[i]);
            uint64_t pages=inode->size?1+(inode->size-1)/FS_PAYLOAD_SIZE:0;
            for (uint64_t page=0;page<pages;page++) {
                size_t index; FsDataEntry found;
                CHECK(fs_find_data_entry(&fs,inode->file_id,inode->file_version,(uint32_t)page,&index)==0);
                CHECK(fs_index_lookup(&fs,inode->file_id,(uint32_t)page,&found)==0);
                CHECK(found.header_slot==fs.data_entries[index].header_slot && found.page_id==fs.data_entries[index].page_id);
            }
        }
    }
}
static void json_string(const char *s)
{
    fputc('"',events);
    for (;*s;s++) {
        unsigned char c=(unsigned char)*s;
        if (c=='"' || c=='\\') { fputc('\\',events); fputc(c,events); }
        else if (c<32) fprintf(events,"\\u%04x",c);
        else fputc(c,events);
    }
    fputc('"',events);
}
static void emit_report(const Case *test,const Report *r)
{
    const char *status=r->status==1?"PASS":r->status==2?"SKIP":"FAIL";
    fprintf(human,"[%s] %-11s %8.2f ms  checks=%" PRIu64 " free=%zu inodes=%zu maps=%zu program=%" PRIu64 "\n",
           status,test->id,r->ms,r->checks,r->free_pages,r->inodes,r->mappings,r->programs);
    if (r->status!=1) fprintf(human,"       %s (line=%d errno=%d)\n",r->reason,r->line,r->error);
    fprintf(events,"{\"event\":\"case_end\",\"case\":"); json_string(test->id);
    fprintf(events,",\"status\":\"%s\",\"checks\":%" PRIu64 ",\"elapsed_ms\":%.3f,\"peak_rss_kib\":%ld,\"line\":%d,\"errno\":%d,\"reason\":",status,r->checks,r->ms,r->rss,r->line,r->error);
    json_string(r->reason); fputs(",\"image\":",events); json_string(r->image);
    fprintf(events,",\"state\":{\"inodes\":%zu,\"dir_entries\":%zu,\"data_mappings\":%zu,\"snapshots\":%zu,\"free_pages\":%zu,\"reserved_pages\":%zu,\"transaction\":%" PRIu64 ",\"index_slot\":%" PRIu64 ",\"index_id\":%" PRIu64 ",\"index_level\":%u}",
        r->inodes,r->entries,r->mappings,r->snapshots,r->free_pages,r->reserved_pages,r->transaction,r->root_slot,r->root_id,r->level);
    fprintf(events,",\"io\":{\"counter_scope\":\"worker_process_only\",\"page_reads\":%" PRIu64 ",\"page_programs\":%" PRIu64 ",\"block_erases\":%" PRIu64 ",\"corrected_chunks\":%" PRIu64 ",\"uncorrectable_reads\":%" PRIu64 ",\"requested_write_bytes\":%" PRIu64 ",\"programmed_raw_bytes\":%" PRIu64 "}",
        r->reads,r->programs,r->erases,r->corrected,r->uncorrectable,r->requested,r->programs*(uint64_t)UBI_RAW_PAGE_SIZE);
    fprintf(events,",\"hardware\":{\"valid\":%s,\"generation\":%" PRIu64 ",\"bad_mask\":%u,\"mapping\":[",r->hardware?"true":"false",r->generation,r->bad);
    for (unsigned i=0;i<FLASH_BLOCK_COUNT;i++) fprintf(events,"%s%u",i?",":"",r->map[i]);
    fputs("],\"erase_counts\":[",events);
    for (unsigned i=0;i<UBI_PEB_COUNT;i++) fprintf(events,"%s%" PRIu64,i?",":"",r->wear[i]);
    fputs("]}}\n",events); fflush(events);
}
static uint64_t number(const char *s)
{
    char *end; errno=0; unsigned long long value=strtoull(s,&end,0);
    if (errno || *s=='-' || *s=='\0' || *end) { fprintf(stderr,"Invalid number: %s\n",s); exit(2); }
    return (uint64_t)value;
}
int main(int argc,char **argv)
{
    if (argc==2 && !strcmp(argv[1],"--list")) {
        events=stdout;
        fputs("{\"schema\":1,\"event\":\"catalog\",\"cases\":[",events);
        for (size_t i=0;i<sizeof(cases)/sizeof(cases[0]);i++) {
            fputs(i?",{\"id\":":"{\"id\":",events); json_string(cases[i].id);
            fputs(",\"name\":",events); json_string(cases[i].name);
            fprintf(events,",\"needs_maint\":%s}",cases[i].needs_maint?"true":"false");
        }
        fputs("]}\n",events); return ferror(events)?1:0;
    }
    human=stdout;
    const char *only=NULL,*json_path=NULL,*maintenance_path="./bin/fs_maint";
    for (int i=1;i<argc;i++) {
        if (i+1>=argc) { fprintf(stderr,"Options: --list | --seed N --rounds N --only CASE --jsonl NEW_FILE --maint EXECUTABLE\n"); return 2; }
        if (!strcmp(argv[i],"--seed")) seed=number(argv[++i]);
        else if (!strcmp(argv[i],"--rounds")) { uint64_t n=number(argv[++i]); if (!n || n>10000) return 2; rounds=(unsigned)n; }
        else if (!strcmp(argv[i],"--only")) only=argv[++i];
        else if (!strcmp(argv[i],"--jsonl")) json_path=argv[++i];
        else if (!strcmp(argv[i],"--maint")) maintenance_path=argv[++i];
        else { fprintf(stderr,"Unknown option: %s\n",argv[i]); return 2; }
    }
    if (!seed) { fprintf(stderr,"Seed must be nonzero.\n"); return 2; }
    if (mkdir("work",0700)==-1 && errno!=EEXIST) { perror("work"); return 2; }
    strcpy(root,"work/fs-tests-XXXXXX"); if (!mkdtemp(root)) { perror("mkdtemp"); return 2; }
    if (!realpath(maintenance_path,maint) || access(maint,X_OK)==-1) maint[0]='\0';
    char default_json[256]; snprintf(default_json,sizeof(default_json),"%s/results.jsonl",root);
    events=json_path && !strcmp(json_path,"-")?stdout:fopen(json_path?json_path:default_json,"wx");
    if (events==stdout) human=stderr;
    if (!events) { perror("Creating JSONL"); return 2; }
    setvbuf(stdout,NULL,_IOLBF,0);
    fputs("{\"schema\":1,\"event\":\"run_start\",\"scope\":\"core-and-simulated-hardware\",\"commit\":",events); json_string(TEST_COMMIT);
    fprintf(events,",\"seed\":%" PRIu64 ",\"rounds\":%u,\"directory\":",seed,rounds); json_string(root); fputs(",\"compiler\":",events); json_string(__VERSION__);
    struct utsname system={0}; if (uname(&system)==0) {
        fputs(",\"kernel\":",events); json_string(system.release);
        fputs(",\"machine\":",events); json_string(system.machine);
    }
    fputs("}\n",events); fflush(events);
    fprintf(human,"Revision: %s | seed=%" PRIu64 " | model operations=%u\nArtifacts: %s\n",TEST_COMMIT,seed,rounds,root);
    unsigned passed=0,failed=0,skipped=0,selected=0; uint64_t assertions=0;
    for (size_t i=0;i<sizeof(cases)/sizeof(cases[0]);i++) {
        const Case *test=&cases[i]; if (only && strcmp(only,test->id)) continue;
        selected++; snprintf(prefix,sizeof(prefix),"%s/%02zu-%s",root,i,test->id); case_id=test->id;
        fprintf(events,"{\"event\":\"case_start\",\"case\":"); json_string(case_id); fputs(",\"description\":",events); json_string(test->name); fputs("}\n",events); fflush(events); fflush(stdout);
        int channel[2]; if (pipe(channel)==-1) { perror("pipe"); return 2; }
        fcntl(channel[0],F_SETFD,FD_CLOEXEC); fcntl(channel[1],F_SETFD,FD_CLOEXEC);
        pid_t child=fork(); if (child<0) { perror("fork"); return 2; }
        if (child==0) {
            setpgid(0,0); close(channel[0]); pipe_out=channel[1]; checks=requested=0; sequence=0;
            rng=seed^(UINT64_C(0x9E3779B97F4A7C15)*(i+1)); if (!rng) rng=1;
            char log[1024]; snprintf(log,sizeof(log),"%s.trace",prefix); trace=fopen(log,"wx"); started=clock_ms();
            if (!trace) finish(0,"Cannot create trace",__LINE__,errno);
            if (test->needs_maint && !maint[0]) finish(2,"Build bin/fs_maint or pass --maint",0,0);
            fresh(); ubi_get_stats(&baseline); started=clock_ms(); test->run(); invariants(); finish(1,"",0,0);
        }
        close(channel[1]); setpgid(child,child); int status=0,timeout=0; double deadline=clock_ms()+120000.0+(!strcmp(test->id,"MODEL")?rounds*20.0:0.0);
        for (;;) {
            pid_t done=waitpid(child,&status,WNOHANG);
            if (done==child) break;
            if (done==-1 && errno!=EINTR) { perror("waitpid"); return 2; }
            if (clock_ms()>deadline) { timeout=1; kill(-child,SIGKILL); while (waitpid(child,&status,0)<0 && errno==EINTR) {} break; }
            struct timespec delay={0,10000000}; nanosleep(&delay,NULL);
        }
        Report report={0}; size_t got=0;
        while (got<sizeof(report)) {
            ssize_t n=read(channel[0],(unsigned char *)&report+got,sizeof(report)-got);
            if (n>0) got+=(size_t)n; else if (n<0 && errno==EINTR) continue; else break;
        }
        close(channel[0]);
        if (timeout || got!=sizeof(report)) { report.status=0; snprintf(report.reason,sizeof(report.reason),"%s; wait status=%d",timeout?"Case timeout":"Worker crashed or returned no report",status); }
        emit_report(test,&report); assertions+=report.checks;
        if (report.status==1) passed++; else if (report.status==2) skipped++; else failed++;
    }
    if (!selected) { fprintf(stderr,"Unknown case: %s\n",only?only:""); fputs("{\"event\":\"run_end\",\"status\":\"ERROR\",\"reason\":\"Unknown case\"}\n",events); fclose(events); return 2; }
    const char *status=failed?"FAIL":skipped?"INCOMPLETE":"PASS";
    fprintf(events,"{\"event\":\"run_end\",\"status\":\"%s\",\"passed\":%u,\"failed\":%u,\"skipped\":%u,\"assertions\":%" PRIu64 ",\"coverage\":{\"live_fuse\":\"not_run\",\"physical_power_cut\":\"not_run\"}}\n",status,passed,failed,skipped,assertions);
    int output_error=ferror(events); if (fclose(events)!=0) output_error=1;
    fprintf(human,"%s: %u passed, %u failed, %u skipped; assertions=%" PRIu64 "\nJSONL: %s\n",status,passed,failed,skipped,assertions,json_path?json_path:default_json);
    return failed || output_error?1:skipped?2:0;
}