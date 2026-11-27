#!/usr/bin/env python3
import hashlib
import json
import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import sys
import tempfile
from datetime import datetime, timezone

BASE = "1ff67ad88194360b642eaca811f86254a3d9ba2c"
PATCH = r"""diff --git a/README.md b/README.md
--- a/README.md
+++ b/README.md
@@ -70,6 +70,15 @@
 
 These additional features belong to our project. They should not be
 interpreted as claims about native UBIFS interfaces.
+
+### Namespace and write-back additions
+
+- Atomic unlink, rmdir and rename, including destination replacement.
+- Hard links sharing inode identity, contents and link counts.
+- Symbolic links, readlink, relative targets and bounded link traversal.
+- Continued access through an open file handle after unlink.
+- Optional bounded filesystem data write-back, enabled for writable FUSE mounts.
+- Offline pruning retaining current state and every named snapshot.
 
 ## Requirements
 
@@ -253,6 +262,19 @@
 
 A resource limit can be reached before the physical image is full.
 
+## Prune obsolete history
+
+With the source unmounted:
+
+```bash
+./bin/fs_maint prune work/images/demo.img work/images/pruned.img
+```
+
+This explicitly retains current state and all named snapshots, discarding
+other historical versions. It preserves inode IDs and checks retained views.
+The source is unchanged and an existing destination is never overwritten.
+Retained checkpoints must fit in the volume; otherwise pruning fails safely.
+
 ## Hardware inspection and tests
 
 Unmount the image before using the hardware tool:
@@ -301,40 +323,34 @@
 
 ## Scope and limitations
 
-- The implementation provides a POSIX subset.
-- Deletion, rename, hard links, symbolic links, special files, xattrs,
-  chmod and chown are not implemented.
-- Access time is stored but is not currently persisted on every read.
-- `ctime` is metadata-change time, not creation time.
-- FUSE runs with one request thread and kernel permission checking.
-- Modifying operations commit synchronously.
-- Write-back caching is not implemented.
-- The persisted index covers file-data mappings.
-- Metadata and history recovery still scan and replay the journal.
-- Tree planning scans RAM mappings and reuses identical stored nodes.
-- Insertions can rewrite more nodes than an incremental tree algorithm.
-- History is retained without automatic pruning.
-- Collection is offline compaction, not background in-place flash GC.
-- UBI and NAND behavior are simulated; Linux MTD devices and native UBI
-  volume formats are not supported.
-- Mapping metadata uses two fixed physical blocks without bad-block
-  replacement.
-- ECC is SECDED per 512 bytes, not a modern NAND BCH/LDPC model.
-- Wear counts describe successfully persisted simulator state; exact wear
-  accounting across interrupted relocation is not guaranteed.
-- Compression was intentionally omitted.
+- This is a POSIX subset using our custom format, not native Linux UBIFS/UBI.
+- Special files, xattrs, chmod and chown are not implemented.
+- Compression is intentionally omitted.
+- Access time is not persisted on every read; ctime is metadata-change time.
+- FUSE uses one request thread and kernel permission checking.
+- Namespace operations and truncation commit synchronously.
+- Buffered data requires sync; close, namespace barriers, cache pressure and
+  graceful unmount also flush it. There is no periodic background flush thread.
+- The cache holds at most eight dirty files and 1 MiB of buffered file data.
+- Errors can be deferred to synchronization. Power loss can discard dirty RAM.
+- Transactions are atomic per operation/file flush, not across all dirty files.
+- Unlinked inode entries remain allocated until offline pruning.
+- RAM tables and the small volume impose fixed capacity limits.
+- The index covers file data; metadata/history recovery still scans the journal.
+- Tree planning can rewrite additional nodes when grouping changes.
+- GC and pruning are offline operations creating a separate image.
+- UBI/NAND behavior is simulated; mapping PEBs 0 and 1 are fixed and not retired.
+- ECC is SECDED per 512 bytes; exhaustive physical crash safety is not claimed.
+- Extended format-4 records require the updated reader. Older binaries cannot
+  interpret symlinks, deletion records or pruning checkpoints.
 
 ## Remaining implementation milestones
 
-The hardware batch does not implement the following planned additions:
-
-- Unlink, rmdir and rename.
-- Hard links, symbolic links and open-file lifetime after unlink.
-- Retention-aware reclamation of obsolete committed history.
-- Write-back caching with explicit synchronization and unmount flushing.
-
-These remain implementation work before final validation of that
-expanded scope.
+The previously planned namespace, linking, write-back and retention features
+are implemented. Final stress validation, FUSE integration evidence and any
+repairs identified by those tests remain before submission.
+
+See [FEATURES.md](docs/FEATURES.md) for the exact semantics and limitations.
 
 ## Evaluation
 
diff --git a/docs/CONTRIBUTIONS.md b/docs/CONTRIBUTIONS.md
--- a/docs/CONTRIBUTIONS.md
+++ b/docs/CONTRIBUTIONS.md
@@ -45,3 +45,10 @@
 - The recorded test results
 - The contribution table
 - The known limitations
+
+
+## Extension work to attribute
+
+Record the actual implementation/review responsibilities and commits for
+namespace transactions, hard/symbolic links, write-back caching, retention
+checkpoints and their tests. Do not infer attribution from this template.
diff --git a/docs/DESIGN.md b/docs/DESIGN.md
--- a/docs/DESIGN.md
+++ b/docs/DESIGN.md
@@ -11,6 +11,7 @@
 | `fs_alloc.c` | RAM allocation state for usable pages |
 | `fs_format.c` | Serialization, field validation, CRC32 and ID watermarks |
 | `fs_store.c` | Typed record storage, loading and append allocation |
+| `fs_extensions.c` | Bounded write-back, cached reads/stat and symlink-aware path traversal |
 | `fs_core.c` | Namespace operations, metadata, reads and operation preparation |
 | `fs_persist.c` | Commit publication, recovery, versions and snapshots |
 | `fs_index.c` | Persisted data-index construction, lookup and inspection |
@@ -288,8 +289,8 @@
 
 ## 11. Versions and snapshots
 
-Opening a file version replays through the transaction that first
-established that inode version.
+Opening a file version replays through the first retained transaction
+representing that inode version. Pruned versions return ENOENT.
 
 A named snapshot records the previously committed filesystem state.
 Opening the snapshot replays through its target transaction.
@@ -333,8 +334,9 @@
 Destination mapping and erase counts can change. Source hardware state
 and source-image bytes remain unchanged.
 
-All committed history remains live under the current retention policy.
-Collection therefore does not reclaim old committed versions.
+The gc command retains all committed history and does not reclaim old
+committed versions. The separate prune command applies the retention policy
+documented in FEATURES.md.
 
 ## 13. Atomicity and concurrency
 
@@ -377,18 +379,34 @@
 
 Compression is intentionally omitted.
 
-The filesystem commits modifications synchronously and reconstructs
-metadata by journal scanning.
-
-## 15. Pending expanded scope
-
-The following remain planned:
-
-- Namespace deletion and rename
-- Hard and symbolic links
-- Open-file lifetime after unlink
-- Retention-aware committed-history reclamation
-- Filesystem write-back caching
-
-The mapping cache in `ubi.c` caches translation metadata. It is not a
-dirty file-data write-back cache.
+The filesystem commits namespace changes synchronously and can buffer
+file-data writes. Recovery reconstructs metadata by journal scanning.
+
+## 15. Namespace, retention and write-back extensions
+
+Namespace deletion/rename, hard and symbolic links, open-file unlink
+behavior, offline retention pruning and bounded data write-back are now
+implemented. Detailed behavior is documented in [FEATURES.md](FEATURES.md).
+
+The UBI translation cache remains separate from filesystem data write-back.
+
+
+
+## 16. Extended records
+
+Directory-entry target ID zero is a deletion tombstone. Inode link count zero
+marks an orphan whose records remain available until pruning. Symlinks use
+inode type 3 and ordinary data records containing the target text.
+
+Checkpoint record kind 0x060E has an eight-byte payload containing value 1.
+It begins a full-state checkpoint transaction and resets replay tables;
+checkpoint inode versions need not begin at 1. Snapshot-reference kind
+0x060F has the 88-byte snapshot layout and restores retained snapshot names.
+
+Pruning writes independent full checkpoints for distinct named-snapshot
+transactions, followed by current state and the snapshot registry. It retains
+transaction targets and inode identities while consuming fresh record IDs.
+Ordinary commits after a checkpoint continue incremental version validation.
+
+These additions extend the private format-4 reader. Older binaries are not
+compatible with records using the extensions.
diff --git a/docs/RESULTS.md b/docs/RESULTS.md
--- a/docs/RESULTS.md
+++ b/docs/RESULTS.md
@@ -168,3 +168,20 @@
 
 They do not establish full POSIX compliance or exhaustive physical flash
 crash safety.
+
+
+## Namespace and write-back development validation
+
+The extension was developed against commit
+1ff67ad88194360b642eaca811f86254a3d9ba2c (UBIFS v1.1).
+
+Strict compilation and development regression checks covered existing
+encoding/create/write tests, new namespace/write-back tests, hardware tests,
+offline pruning, snapshot preservation, GC and backup/restore. The new core
+tests were also checked with AddressSanitizer and UndefinedBehaviorSanitizer;
+LeakSanitizer was disabled because of the development environment.
+
+Live FUSE execution remains to be recorded on Ubuntu/WSL. Final source
+commit, logs, workload counts and performance measurements remain pending.
+The one-run updater validates its temporary build before installing changes;
+its success does not establish exhaustive fault-injection coverage.
diff --git a/docs/TEST_PLAN.md b/docs/TEST_PLAN.md
--- a/docs/TEST_PLAN.md
+++ b/docs/TEST_PLAN.md
@@ -218,8 +218,18 @@
 
 ## Expanded-scope gate
 
-Deletion, rename, links, retention-aware reclamation and write-back
-caching need separate tests after their implementation.
-
-Until then, report them as pending features or unsupported operations
-rather than passed functionality.
+The namespace, link, write-back and pruning extensions are implemented.
+Run tests/test_features.c against four freshly formatted images. It covers
+dirty-read/stat visibility, absence of page programming before flush,
+snapshot barriers, hard-link aliases, unlinked handles, symlinks, rename,
+directory link counts, remounts and cache-pressure flushing.
+
+Final evaluation must additionally cover deferred ENOSPC/I/O failures,
+process termination with dirty cache, O_SYNC/O_DSYNC, live FUSE commands,
+relative symlinks and loops, rename replacement/type errors, and pruning
+across multiple snapshots. Verify that discarded versions return ENOENT,
+retained views remain identical, IDs are not reused, and source hashes do
+not change. Test a retained checkpoint set that cannot fit in the volume.
+
+Passing the updater's regression tests is not a substitute for the final
+stress suite or live FUSE validation.
diff --git a/docs/UBI_HARDWARE.md b/docs/UBI_HARDWARE.md
--- a/docs/UBI_HARDWARE.md
+++ b/docs/UBI_HARDWARE.md
@@ -237,8 +237,9 @@
 New formatting creates mapped NAND images. Hardware inspection requires
 the mapped format.
 
-The current collector preserves all committed history. UBI remapping
-does not itself provide retention-aware filesystem garbage collection.
+The gc command preserves all committed history. The separate prune command
+retains current state and named snapshots using full checkpoints. UBI
+remapping remains independent of filesystem retention policy.
 
 ## Remaining limits
 
@@ -256,3 +257,7 @@
 coverage.
 
 See [RESULTS.md](RESULTS.md) for recorded validation status.
+
+
+Filesystem data write-back is implemented above this layer in
+`fs_extensions.c`; the translation cache in `ubi.c` has a separate role.
diff --git a/docs/evidence/README.md b/docs/evidence/README.md
--- a/docs/evidence/README.md
+++ b/docs/evidence/README.md
@@ -52,3 +52,14 @@
 - Backup/restore hashes including the complete physical image.
 - GC results and an unchanged source-image hash.
 - Live FUSE commands using a newly formatted NAND image.
+
+
+
+
+## Extension evidence to capture
+
+- New tests/test_features.c output and tested source commit.
+- Buffered reads/stat before sync and persisted state after sync/remount.
+- FUSE hard links, symlinks, rename and open-file unlink behavior.
+- Pruning output, retained snapshot comparisons and unchanged source hashes.
+- Deferred-write failure and recovery results.
diff --git a/include/fs_core.h b/include/fs_core.h
--- a/include/fs_core.h
+++ b/include/fs_core.h
@@ -41,9 +41,11 @@
     char name[FS_SNAPSHOT_NAME_MAX + 1];
 } FsSnapshot;
 
+struct FsWriteback;
 typedef struct FsContext
 {
     int fd;
+    struct FsWriteback *writeback;
     int recovery_required;
     int read_only;
     uint64_t last_transaction_id;
@@ -100,4 +102,20 @@
 
 int fs_open_version(int fd, uint64_t file_id, uint64_t version, FsContext *view);
 
+
+int fs_set_writeback(FsContext *, int);
+int fs_device_sync(FsContext *);
+int fs_disk_stat(const FsContext *, uint64_t, FsInode *);
+int fs_disk_read(const FsContext *, uint64_t, uint64_t, unsigned char *, size_t, size_t *);
+int fs_commit_write(FsContext *, uint64_t, uint64_t, const unsigned char *, size_t, uint64_t, size_t *);
+int fs_commit_truncate(FsContext *, uint64_t, uint64_t, uint64_t);
+int fs_lookup_path_follow(const FsContext *, const char *, int, uint64_t *);
+int fs_readlink(const FsContext *, uint64_t, char *, size_t, size_t *);
+int fs_unlink(FsContext *, uint64_t, const char *, uint64_t);
+int fs_rmdir(FsContext *, uint64_t, const char *, uint64_t);
+int fs_link(FsContext *, uint64_t, uint64_t, const char *, uint64_t);
+int fs_symlink(FsContext *, uint64_t, const char *, const char *, uint32_t, uint32_t, uint64_t, uint64_t *);
+int fs_rename(FsContext *, uint64_t, const char *, uint64_t, const char *, uint64_t);
+int fs_checkpoint_export(const FsContext *, FsContext *, uint64_t, int);
+
 #endif
diff --git a/include/fs_format.h b/include/fs_format.h
--- a/include/fs_format.h
+++ b/include/fs_format.h
@@ -23,6 +23,9 @@
 #define RECORD_KIND_FILE_DATA 0x0607
 #define FS_TYPE_REGULAR 1
 #define FS_TYPE_DIRECTORY 2
+#define FS_TYPE_SYMLINK 3
+#define RECORD_KIND_CHECKPOINT 0x060E
+#define RECORD_KIND_SNAPSHOT_REF 0x060F
 #define FS_DIR_ENTRY_ENCODED_SIZE 276
 #define FS_NAME_MAX 255
 #define RECORD_KIND_INODE 0x0608
diff --git a/src/fs_core.c b/src/fs_core.c
--- a/src/fs_core.c
+++ b/src/fs_core.c
@@ -374,7 +374,7 @@
     return -1;
 }
 
-int fs_read_file (const FsContext *fs, uint64_t file_id, uint64_t file_offset, unsigned char* buffer, size_t length, size_t *bytes_read)
+int fs_disk_read (const FsContext *fs, uint64_t file_id, uint64_t file_offset, unsigned char* buffer, size_t length, size_t *bytes_read)
 {
     if (fs == NULL || bytes_read == NULL || (length != 0 && buffer == NULL)) 
     {
@@ -396,7 +396,7 @@
         errno = EISDIR;
         return -1;
     }
-    if (inode->type != FS_TYPE_REGULAR) 
+    if (inode->type != FS_TYPE_REGULAR && inode->type != FS_TYPE_SYMLINK)
     {
         errno = EINVAL;
         return -1;
@@ -525,7 +525,7 @@
         {
             old_length = (size_t)(old.size - start > FS_PAYLOAD_SIZE ? FS_PAYLOAD_SIZE : old.size - start);
             size_t read_count;
-            if (fs_read_file(fs, file_id, start, payload, old_length, &read_count) == -1)
+            if (fs_disk_read(fs, file_id, start, payload, old_length, &read_count) == -1)
             {
                 return -1;
             }
@@ -608,7 +608,7 @@
         if (old_length != 0) 
         {
             size_t read_count;
-            if (fs_read_file(fs, file_id, start, payload, old_length, &read_count) == -1)
+            if (fs_disk_read(fs, file_id, start, payload, old_length, &read_count) == -1)
             {
                 return -1;
             }
@@ -664,7 +664,7 @@
     *bytes_written = length;
     return 0;
 }
-int fs_sync(FsContext *fs)
+int fs_device_sync(FsContext *fs)
 {
     if (fs == NULL) {
         errno = EINVAL;
@@ -692,7 +692,7 @@
     return result;
 }
 
-int fs_stat(const FsContext *fs, uint64_t file_id, FsInode *result)
+int fs_disk_stat(const FsContext *fs, uint64_t file_id, FsInode *result)
 {
     if (fs == NULL || result == NULL) 
     {
@@ -705,103 +705,6 @@
         return -1;
     }
     *result = fs->inodes[index].inode;
-    return 0;
-}
-int fs_lookup_path(const FsContext *fs, const char *path, uint64_t *file_id)
-{
-    if (fs == NULL || path == NULL || file_id == NULL || path[0] != '/') 
-    {
-        errno = EINVAL;
-        return -1;
-    }
-    if (fs->dir_entry_count > FS_MAX_DIR_ENTRIES) 
-    {
-        errno = EINVAL;
-        return -1;
-    }
-    uint64_t current = 1;
-    size_t index;
-    if (fs_find_inode(fs, current, &index) == -1)
-    {
-        return -1;
-    }
-    if (fs->inodes[index].inode.type != FS_TYPE_DIRECTORY) 
-    {
-        errno = EIO;
-        return -1;
-    }
-    const char *position = path + 1;
-    while (*position != '\0') 
-    {
-        while (*position == '/')
-        {
-            position++;
-        }
-        if (fs_find_inode(fs, current, &index) == -1)
-        {
-            return -1;
-        }
-        if (fs->inodes[index].inode.type != FS_TYPE_DIRECTORY) 
-        {
-            errno = ENOTDIR;
-            return -1;
-        }
-        if (*position == '\0')
-        {
-            break;
-        }
-        const char *name = position;
-        while (*position != '\0' && *position != '/')
-        {
-            position++;
-        }
-        size_t length = (size_t)(position - name);
-        if (length == 1 && name[0] == '.')
-        {
-            continue;
-        }
-        if (length == 2 && name[0] == '.' && name[1] == '.') 
-        {
-            if (current == 1)
-            {
-                continue;
-            }
-            uint64_t parent = 0;
-            size_t matches = 0;
-            for (size_t i = 0; i < fs->dir_entry_count; i++) 
-            {
-                if (fs->dir_entries[i].entry.target_id == current) 
-                {
-                    parent = fs->dir_entries[i].entry.parent_id;
-                    matches++;
-                }
-            }
-            if (matches != 1 || parent == 0 || parent == current) 
-            {
-                errno = EIO;
-                return -1;
-            }
-            if (fs_find_inode(fs, parent, &index) == -1) 
-            {
-                errno = EIO;
-                return -1;
-            }
-            if (fs->inodes[index].inode.type != FS_TYPE_DIRECTORY) 
-            {
-                errno = EIO;
-                return -1;
-            }
-            current = parent;
-            continue;
-        }
-        uint64_t child;
-        if (fs_lookup_child(fs, current, name, length, &child) == -1)
-        {
-            return -1;
-        }
-        current = child;
-    }
-    *file_id = current;
     return 0;
 }
 int fs_readdir(const FsContext *fs, uint64_t directory_id, size_t *cursor, FsDirEntry *result)
diff --git a/src/fs_format.c b/src/fs_format.c
--- a/src/fs_format.c
+++ b/src/fs_format.c
@@ -161,6 +161,9 @@
             return length == FS_INDEX_NODE_ENCODED_SIZE;
         case RECORD_KIND_INDEX_ROOT:
             return length == FS_INDEX_ROOT_ENCODED_SIZE;
+        case RECORD_KIND_CHECKPOINT:
+            return length == 8;
+        case RECORD_KIND_SNAPSHOT_REF:
         case RECORD_KIND_SNAPSHOT:
             return length == FS_SNAPSHOT_ENCODED_SIZE;
         default:
@@ -257,7 +260,8 @@
 static int fs_inode_valid(const FsInode *inode)
 {
     if (inode->file_id == 0 || inode->file_version == 0 ||
-        (inode->type != FS_TYPE_REGULAR && inode->type != FS_TYPE_DIRECTORY) ||
+        (inode->type != FS_TYPE_REGULAR && inode->type != FS_TYPE_DIRECTORY &&
+         inode->type != FS_TYPE_SYMLINK) ||
         (inode->permissions & ~07777U) != 0) {
         errno = EINVAL;
         return -1;
@@ -266,7 +270,7 @@
 }
 static int fs_dir_entry_valid(const FsDirEntry *entry)
 {
-    if (entry->parent_id == 0 || entry->target_id == 0 ||
+    if (entry->parent_id == 0 ||
         entry->name_length == 0 || entry->name_length > FS_NAME_MAX) {
         errno = EINVAL;
         return -1;
diff --git a/src/fs_index.c b/src/fs_index.c
--- a/src/fs_index.c
+++ b/src/fs_index.c
@@ -215,7 +215,7 @@
     size_t count = 0;
     for (size_t i = 0; i < fs->inode_count; i++) {
         const FsInode *inode = &fs->inodes[i].inode;
-        if (inode->type != FS_TYPE_REGULAR)
+        if (inode->type != FS_TYPE_REGULAR && inode->type != FS_TYPE_SYMLINK)
             continue;
         uint64_t pages = inode->size == 0 ? 0 :
                          1 + (inode->size - 1) / FS_PAYLOAD_SIZE;
@@ -313,7 +313,7 @@
     }
     for (size_t i = 0; i < fs->inode_count; i++) {
         const FsInode *inode = &fs->inodes[i].inode;
-        if (inode->type != FS_TYPE_REGULAR)
+        if (inode->type != FS_TYPE_REGULAR && inode->type != FS_TYPE_SYMLINK)
             continue;
         uint64_t pages = inode->size == 0 ? 0 :
                          1 + (inode->size - 1) / FS_PAYLOAD_SIZE;
diff --git a/src/fs_persist.c b/src/fs_persist.c
--- a/src/fs_persist.c
+++ b/src/fs_persist.c
@@ -35,13 +35,13 @@
     header.page_id = pending->next_page_id++;
     header.transaction_id = transaction;
     header.payload_length = FS_COMMIT_ENCODED_SIZE;
-    if (fs_sync(pending) == -1)
+    if (fs_device_sync(pending) == -1)
         return -1;
     size_t slot;
     if (fs_append_record(pending->fd, &pending->allocator, &header,
                          payload, &slot) == -1)
         return -1;
-    int result = fs_sync(pending);
+    int result = fs_device_sync(pending);
     if (result == 0)
         pending->last_transaction_id = transaction;
     return result;
@@ -105,6 +105,8 @@
         return -1;
     }
     if (writable(fs) == -1)
+        return -1;
+    if (fs_sync(fs) == -1)
         return -1;
     FsContext pending = *fs;
     uint64_t id = 0;
@@ -133,7 +135,7 @@
     return create_object(fs, parent_id, name, length, permissions,
                           uid, gid, now, created, 1);
 }
-int fs_write_file(FsContext *fs, uint64_t file_id, uint64_t offset,
+int fs_commit_write(FsContext *fs, uint64_t file_id, uint64_t offset,
                   const unsigned char *buffer, size_t length,
                   uint64_t now, size_t *written)
 {
@@ -192,8 +194,11 @@
     if (header.file_id != 0 || header.file_version != 0 ||
         header.file_page_index != 0 || fs_get_u32_le(payload + 20) != 0 ||
         snapshot.transaction_id == 0 ||
-        snapshot.transaction_id != fs->last_transaction_id ||
-        snapshot.transaction_id >= header.transaction_id ||
+        (header.record_kind == RECORD_KIND_SNAPSHOT &&
+         (snapshot.transaction_id != fs->last_transaction_id ||
+          snapshot.transaction_id >= header.transaction_id)) ||
+        (header.record_kind == RECORD_KIND_SNAPSHOT_REF &&
+         snapshot.transaction_id > header.transaction_id) ||
         !snapshot_name_valid((const char *)payload + 24, snapshot.name_length))
         return bad_image();
     if (fs->snapshot_count >= FS_MAX_SNAPSHOTS)
@@ -209,6 +214,21 @@
 static int apply_transaction(FsContext *fs, const StoredRecord *records,
                               const size_t *members, size_t count)
 {
+    int checkpoint = 0;
+    for (size_t i = 0; i < count; i++)
+        if (records[members[i]].header.record_kind == RECORD_KIND_CHECKPOINT) {
+            if (checkpoint || i != 0)
+                return bad_image();
+            unsigned char marker[FS_PAYLOAD_SIZE];
+            PageHeader h;
+            if (fs_load_data_record(fs->fd, records[members[i]].slot, &h, marker) == -1 ||
+                h.file_id != 0 || h.file_version != 0 || h.file_page_index != 0 ||
+                fs_get_u64_le(marker) != 1)
+                return bad_image();
+            checkpoint = 1;
+            fs->inode_count = fs->dir_entry_count = fs->data_entry_count = 0;
+            fs->snapshot_count = 0;
+        }
     size_t root_slot = 0, roots = 0;
     unsigned char payload[FS_PAYLOAD_SIZE];
     PageHeader header;
@@ -238,10 +258,10 @@
             return -1;
         }
         if (old.file_version == UINT64_MAX ||
-            inode.file_version != old.file_version + 1 ||
+            (!checkpoint && inode.file_version != old.file_version + 1) ||
             (old.file_id != 0 && old.type != inode.type))
             return bad_image();
-        if (inode.type == FS_TYPE_REGULAR) {
+        if (inode.type == FS_TYPE_REGULAR || inode.type == FS_TYPE_SYMLINK) {
             uint64_t pages = inode.size == 0 ? 0 :
                              1 + (inode.size - 1) / FS_PAYLOAD_SIZE;
             if (pages > FS_MAX_DATA_ENTRIES - fs->data_entry_count)
@@ -304,14 +324,16 @@
         if (record->header.record_kind == RECORD_KIND_FILE_DATA) {
             size_t index;
             if (fs_find_inode(fs, record->header.file_id, &index) == -1 ||
-                fs->inodes[index].inode.type != FS_TYPE_REGULAR ||
+                (fs->inodes[index].inode.type != FS_TYPE_REGULAR &&
+                 fs->inodes[index].inode.type != FS_TYPE_SYMLINK) ||
                 fs->inodes[index].inode.file_version != record->header.file_version ||
                 (uint64_t)record->header.file_page_index * FS_PAYLOAD_SIZE >=
                     fs->inodes[index].inode.size)
                 return bad_image();
             continue;
         }
-        if (record->header.record_kind == RECORD_KIND_INODE)
+        if (record->header.record_kind == RECORD_KIND_INODE ||
+            record->header.record_kind == RECORD_KIND_CHECKPOINT)
             continue;
         if (record->header.record_kind == RECORD_KIND_INDEX_NODE)
             continue;
@@ -322,7 +344,8 @@
             continue;
         }
         if (record->header.record_kind != RECORD_KIND_DIR_ENTRY) {
-            if (record->header.record_kind != RECORD_KIND_SNAPSHOT)
+            if (record->header.record_kind != RECORD_KIND_SNAPSHOT &&
+                (!checkpoint || record->header.record_kind != RECORD_KIND_SNAPSHOT_REF))
                 return bad_image();
             if (replay_snapshot(fs, record->slot) == -1)
                 return -1;
@@ -336,7 +359,8 @@
         size_t parent, target;
         if (header.file_id != entry.parent_id ||
             fs_find_inode(fs, entry.parent_id, &parent) == -1 ||
-            fs_find_inode(fs, entry.target_id, &target) == -1 ||
+            (entry.target_id != 0 &&
+             fs_find_inode(fs, entry.target_id, &target) == -1) ||
             fs->inodes[parent].inode.type != FS_TYPE_DIRECTORY ||
             fs->inodes[parent].inode.file_version != header.file_version)
             return bad_image();
@@ -349,6 +373,14 @@
                 index = j;
                 break;
             }
+        if (entry.target_id == 0) {
+            if (index == fs->dir_entry_count)
+                return bad_image();
+            memmove(fs->dir_entries + index, fs->dir_entries + index + 1,
+                    (fs->dir_entry_count - index - 1) * sizeof(fs->dir_entries[0]));
+            fs->dir_entry_count--;
+            continue;
+        }
         if (index == FS_MAX_DIR_ENTRIES) {
             errno = ENOSPC;
             return -1;
@@ -508,7 +540,7 @@
     return 0;
 }
 
-int fs_truncate_file(FsContext *fs, uint64_t file_id, uint64_t size, uint64_t now)
+int fs_commit_truncate(FsContext *fs, uint64_t file_id, uint64_t size, uint64_t now)
 {
     if (writable(fs) == -1)
         return -1;
@@ -529,7 +561,7 @@
     if (size > inode.size) {
         unsigned char zero = 0;
         size_t written;
-        return fs_write_file(fs, file_id, size - 1, &zero, 1, now, &written);
+        return fs_commit_write(fs, file_id, size - 1, &zero, 1, now, &written);
     }
     if (fs->data_entry_count > FS_MAX_DATA_ENTRIES) {
         errno = EINVAL;
@@ -563,7 +595,7 @@
         size_t needed = (size_t)(size - start);
         if (needed > FS_PAYLOAD_SIZE)
             needed = FS_PAYLOAD_SIZE;
-        if (fs_read_file(fs, file_id, start, payload, needed, &count) == -1)
+        if (fs_disk_read(fs, file_id, start, payload, needed, &count) == -1)
             return -1;
         if (count != needed) {
             errno = EIO;
@@ -637,6 +669,8 @@
         return -1;
     }
     if (writable(fs) == -1)
+        return -1;
+    if (fs_sync(fs) == -1)
         return -1;
     if (fs->snapshot_count > FS_MAX_SNAPSHOTS) {
         errno = EINVAL;
@@ -692,3 +726,448 @@
     return finish_pending(fs, &pending, result, fs->next_page_id,
                            fs->next_transaction_id);
 }
+
+static int ns_error(int value)
+{
+    errno = value;
+    return -1;
+}
+static int ns_name(const char *name)
+{
+    if (name == NULL || *name == '\0' || strlen(name) > FS_NAME_MAX ||
+        strchr(name, '/') || strcmp(name, ".") == 0 || strcmp(name, "..") == 0)
+        return ns_error(EINVAL);
+    return 0;
+}
+static int ns_entry(const FsContext *fs, uint64_t parent, const char *name, size_t *index)
+{
+    return fs_find_dir_entry(fs, parent, name, strlen(name), index);
+}
+static int ns_emit(FsContext *fs, uint64_t transaction, uint16_t kind,
+                     uint64_t file, uint64_t version, uint32_t page,
+                     const unsigned char *payload, uint32_t length, size_t *slot)
+{
+    if (fs->next_page_id == 0 || fs->next_page_id == UINT64_MAX)
+        return ns_error(EOVERFLOW);
+    PageHeader h = {0};
+    h.magic = PH_MAGIC;
+    h.format_version = FORMAT_VERSION;
+    h.record_kind = kind;
+    h.page_id = fs->next_page_id++;
+    h.transaction_id = transaction;
+    h.file_id = file;
+    h.file_version = version;
+    h.file_page_index = page;
+    h.payload_length = length;
+    return fs_append_record(fs->fd, &fs->allocator, &h, payload, slot);
+}
+static int ns_touch(FsContext *pending, const FsContext *old, size_t index,
+                      uint64_t now, int directory)
+{
+    FsInode *inode = &pending->inodes[index].inode;
+    if (inode->file_version == old->inodes[index].inode.file_version) {
+        if (inode->file_version == UINT64_MAX)
+            return ns_error(EOVERFLOW);
+        inode->file_version++;
+    }
+    inode->ctime = now;
+    if (directory)
+        inode->mtime = now;
+    return 0;
+}
+static void ns_remove(FsContext *fs, size_t index)
+{
+    memmove(fs->dir_entries + index, fs->dir_entries + index + 1,
+            (fs->dir_entry_count - index - 1) * sizeof(fs->dir_entries[0]));
+    fs->dir_entry_count--;
+}
+static int ns_empty(const FsContext *fs, uint64_t id)
+{
+    for (size_t i = 0; i < fs->dir_entry_count; i++)
+        if (fs->dir_entries[i].entry.parent_id == id)
+            return ns_error(ENOTEMPTY);
+    return 0;
+}
+static int ns_add(FsContext *fs, uint64_t parent, const char *name, uint64_t id)
+{
+    if (fs->dir_entry_count >= FS_MAX_DIR_ENTRIES)
+        return ns_error(ENOSPC);
+    FsDirectoryEntry *entry = &fs->dir_entries[fs->dir_entry_count++];
+    *entry = (FsDirectoryEntry){0};
+    entry->entry.parent_id = parent;
+    entry->entry.target_id = id;
+    entry->entry.name_length = (uint32_t)strlen(name);
+    memcpy(entry->entry.name, name, strlen(name));
+    return 0;
+}
+static int ns_store(FsContext *old, FsContext *pending, uint64_t new_link,
+                      const char *target)
+{
+    if (pending->next_transaction_id == 0 ||
+        pending->next_transaction_id == UINT64_MAX ||
+        pending->next_page_id == 0 ||
+        pending->next_page_id > UINT64_MAX - FLASH_PAGE_COUNT)
+        return ns_error(EOVERFLOW);
+    uint64_t first = pending->next_page_id;
+    uint64_t transaction = pending->next_transaction_id++;
+    unsigned char payload[FS_PAYLOAD_SIZE];
+    int result = 0;
+    for (size_t i = 0; i < pending->inode_count && result == 0; i++) {
+        FsInode *inode = &pending->inodes[i].inode;
+        if (i < old->inode_count &&
+            memcmp(inode, &old->inodes[i].inode, sizeof(*inode)) == 0)
+            continue;
+        if (inode->type != FS_TYPE_DIRECTORY) {
+            size_t pages = inode->size == 0 ? 0 :
+                           (size_t)(1 + (inode->size - 1) / FS_PAYLOAD_SIZE);
+            if (pages > FS_MAX_DATA_ENTRIES - pending->data_entry_count) {
+                result = ns_error(ENOSPC);
+                break;
+            }
+            for (size_t page = 0; page < pages; page++) {
+                FsDataEntry entry = {0};
+                if (inode->file_id == new_link) {
+                    size_t start = page * FS_PAYLOAD_SIZE;
+                    size_t length = (size_t)inode->size - start;
+                    if (length > FS_PAYLOAD_SIZE)
+                        length = FS_PAYLOAD_SIZE;
+                    entry.page_id = pending->next_page_id;
+                    if (ns_emit(pending, transaction, RECORD_KIND_FILE_DATA,
+                                 inode->file_id, inode->file_version, (uint32_t)page,
+                                 (const unsigned char *)target + start,
+                                 (uint32_t)length, &entry.header_slot) == -1) {
+                        result = -1;
+                        break;
+                    }
+                } else {
+                    size_t previous;
+                    if (fs_find_data_entry(old, inode->file_id,
+                         old->inodes[i].inode.file_version, (uint32_t)page,
+                         &previous) == -1) {
+                        result = -1;
+                        break;
+                    }
+                    entry = old->data_entries[previous];
+                }
+                entry.file_id = inode->file_id;
+                entry.file_version = inode->file_version;
+                entry.file_page_index = (uint32_t)page;
+                pending->data_entries[pending->data_entry_count++] = entry;
+            }
+        }
+        if (result == 0) {
+            result = fs_encode_inode(inode, payload);
+            if (result == 0)
+                result = ns_emit(pending, transaction, RECORD_KIND_INODE,
+                    inode->file_id, inode->file_version, 0, payload,
+                    INODE_ENCODED_SIZE, &pending->inodes[i].header_slot);
+        }
+    }
+    for (size_t pass = 0; pass < 2 && result == 0; pass++) {
+        const FsContext *from = pass == 0 ? old : pending;
+        const FsContext *other = pass == 0 ? pending : old;
+        for (size_t i = 0; i < from->dir_entry_count && result == 0; i++) {
+            FsDirEntry entry = from->dir_entries[i].entry;
+            size_t match;
+            int exists = ns_entry(other, entry.parent_id, entry.name, &match) == 0;
+            if (pass == 0 && exists)
+                continue;
+            if (pass == 1 && exists &&
+                other->dir_entries[match].entry.target_id == entry.target_id)
+                continue;
+            if (pass == 0)
+                entry.target_id = 0;
+            size_t parent, slot;
+            if (fs_find_inode(pending, entry.parent_id, &parent) == -1 ||
+                fs_encode_dir_entry(&entry, payload) == -1) {
+                result = -1;
+                break;
+            }
+            result = ns_emit(pending, transaction, RECORD_KIND_DIR_ENTRY,
+                entry.parent_id, pending->inodes[parent].inode.file_version, 0,
+                payload, FS_DIR_ENTRY_ENCODED_SIZE, &slot);
+            if (result == 0 && pass == 1)
+                pending->dir_entries[i].header_slot = slot;
+        }
+    }
+    return finish_pending(old, pending, result, first, transaction);
+}
+static int ns_begin(FsContext *fs, uint64_t parent, const char *name, size_t *pi)
+{
+    if (ns_name(name) == -1 || writable(fs) == -1)
+        return -1;
+    if (fs->inode_count > FS_MAX_INODES ||
+        fs->dir_entry_count > FS_MAX_DIR_ENTRIES ||
+        fs->data_entry_count > FS_MAX_DATA_ENTRIES)
+        return ns_error(EINVAL);
+    if (fs_find_inode(fs, parent, pi) == -1)
+        return -1;
+    if (fs->inodes[*pi].inode.type != FS_TYPE_DIRECTORY)
+        return ns_error(ENOTDIR);
+    return fs_sync(fs);
+}
+static int ns_delete(FsContext *fs, uint64_t parent, const char *name,
+                       uint64_t now, int directory)
+{
+    size_t pi, di, ti;
+    if (ns_begin(fs, parent, name, &pi) == -1 ||
+        ns_entry(fs, parent, name, &di) == -1 ||
+        fs_find_inode(fs, fs->dir_entries[di].entry.target_id, &ti) == -1)
+        return -1;
+    FsInode inode = fs->inodes[ti].inode;
+    if (inode.file_id == 1)
+        return ns_error(EBUSY);
+    if ((inode.type == FS_TYPE_DIRECTORY) != directory)
+        return ns_error(directory ? ENOTDIR : EISDIR);
+    if (directory && ns_empty(fs, inode.file_id) == -1)
+        return -1;
+    FsContext pending = *fs;
+    if (inode.link_count == 0)
+        return ns_error(EIO);
+    pending.inodes[ti].inode.link_count = directory ? 0 : inode.link_count - 1;
+    if (directory) {
+        if (pending.inodes[pi].inode.link_count <= 2)
+            return ns_error(EIO);
+        pending.inodes[pi].inode.link_count--;
+    }
+    if (ns_touch(&pending, fs, ti, now, directory) == -1 ||
+        ns_touch(&pending, fs, pi, now, 1) == -1)
+        return -1;
+    ns_remove(&pending, di);
+    return ns_store(fs, &pending, 0, NULL);
+}
+int fs_unlink(FsContext *fs, uint64_t parent, const char *name, uint64_t now)
+{
+    return ns_delete(fs, parent, name, now, 0);
+}
+int fs_rmdir(FsContext *fs, uint64_t parent, const char *name, uint64_t now)
+{
+    return ns_delete(fs, parent, name, now, 1);
+}
+int fs_link(FsContext *fs, uint64_t target, uint64_t parent,
+               const char *name, uint64_t now)
+{
+    size_t pi, ti, di;
+    if (ns_begin(fs, parent, name, &pi) == -1 ||
+        fs_find_inode(fs, target, &ti) == -1)
+        return -1;
+    FsInode inode = fs->inodes[ti].inode;
+    if (inode.type == FS_TYPE_DIRECTORY)
+        return ns_error(EPERM);
+    if (inode.link_count == 0)
+        return ns_error(ENOENT);
+    if (inode.link_count >= UINT32_MAX)
+        return ns_error(EMLINK);
+    if (ns_entry(fs, parent, name, &di) == 0)
+        return ns_error(EEXIST);
+    if (errno != ENOENT)
+        return -1;
+    FsContext pending = *fs;
+    if (ns_add(&pending, parent, name, target) == -1 ||
+        ns_touch(&pending, fs, ti, now, 0) == -1 ||
+        ns_touch(&pending, fs, pi, now, 1) == -1)
+        return -1;
+    pending.inodes[ti].inode.link_count++;
+    return ns_store(fs, &pending, 0, NULL);
+}
+int fs_symlink(FsContext *fs, uint64_t parent, const char *name,
+                  const char *target, uint32_t uid, uint32_t gid,
+                  uint64_t now, uint64_t *created)
+{
+    if (target == NULL || created == NULL || *target == '\0' || strlen(target) >= 4096)
+        return ns_error(EINVAL);
+    size_t pi, di;
+    if (ns_begin(fs, parent, name, &pi) == -1)
+        return -1;
+    if (ns_entry(fs, parent, name, &di) == 0)
+        return ns_error(EEXIST);
+    if (errno != ENOENT)
+        return -1;
+    if (fs->inode_count == FS_MAX_INODES)
+        return ns_error(ENOSPC);
+    if (fs->next_file_id == 0 || fs->next_file_id == UINT64_MAX)
+        return ns_error(EOVERFLOW);
+    FsContext pending = *fs;
+    FsInode inode = {0};
+    inode.file_id = pending.next_file_id++;
+    inode.file_version = 1;
+    inode.type = FS_TYPE_SYMLINK;
+    inode.permissions = 0777;
+    inode.link_count = 1;
+    inode.uid = uid;
+    inode.gid = gid;
+    inode.size = strlen(target);
+    inode.atime = inode.mtime = inode.ctime = now;
+    pending.inodes[pending.inode_count++].inode = inode;
+    if (ns_add(&pending, parent, name, inode.file_id) == -1 ||
+        ns_touch(&pending, fs, pi, now, 1) == -1)
+        return -1;
+    if (ns_store(fs, &pending, inode.file_id, target) == -1)
+        return -1;
+    *created = inode.file_id;
+    return 0;
+}
+int fs_rename(FsContext *fs, uint64_t from_parent, const char *from,
+                 uint64_t to_parent, const char *to, uint64_t now)
+{
+    size_t fp, tp, di, si, destination = 0;
+    if (ns_begin(fs, from_parent, from, &fp) == -1 ||
+        ns_begin(fs, to_parent, to, &tp) == -1 ||
+        ns_entry(fs, from_parent, from, &di) == -1 ||
+        fs_find_inode(fs, fs->dir_entries[di].entry.target_id, &si) == -1)
+        return -1;
+    uint64_t source = fs->inodes[si].inode.file_id;
+    int directory = fs->inodes[si].inode.type == FS_TYPE_DIRECTORY;
+    if (source == 1)
+        return ns_error(EBUSY);
+    int exists = ns_entry(fs, to_parent, to, &destination) == 0;
+    if (!exists && errno != ENOENT)
+        return -1;
+    size_t victim = 0;
+    if (exists) {
+        if (fs_find_inode(fs, fs->dir_entries[destination].entry.target_id, &victim) == -1)
+            return -1;
+        if (fs->inodes[victim].inode.file_id == source)
+            return 0;
+        int target_dir = fs->inodes[victim].inode.type == FS_TYPE_DIRECTORY;
+        if (directory != target_dir)
+            return ns_error(directory ? ENOTDIR : EISDIR);
+        if (target_dir && ns_empty(fs, fs->inodes[victim].inode.file_id) == -1)
+            return -1;
+    }
+    if (directory) {
+        uint64_t current = to_parent;
+        for (size_t depth = 0; ; depth++) {
+            if (current == source)
+                return ns_error(EINVAL);
+            if (current == 1)
+                break;
+            if (depth >= FS_MAX_INODES)
+                return ns_error(EIO);
+            uint64_t parent = 0;
+            for (size_t i = 0; i < fs->dir_entry_count; i++)
+                if (fs->dir_entries[i].entry.target_id == current)
+                    parent = fs->dir_entries[i].entry.parent_id;
+            if (parent == 0)
+                return ns_error(EIO);
+            current = parent;
+        }
+    }
+    FsContext pending = *fs;
+    if (exists) {
+        FsInode *inode = &pending.inodes[victim].inode;
+        if (inode->link_count == 0)
+            return ns_error(EIO);
+        inode->link_count = directory ? 0 : inode->link_count - 1;
+        if (ns_touch(&pending, fs, victim, now, directory) == -1)
+            return -1;
+        ns_remove(&pending, destination);
+    }
+    if (ns_entry(&pending, from_parent, from, &di) == -1)
+        return -1;
+    ns_remove(&pending, di);
+    if (ns_add(&pending, to_parent, to, source) == -1)
+        return -1;
+    if (directory) {
+        if (fp != tp) {
+            if (pending.inodes[fp].inode.link_count <= 2 ||
+                pending.inodes[tp].inode.link_count >= UINT32_MAX)
+                return ns_error(EOVERFLOW);
+            pending.inodes[fp].inode.link_count--;
+            pending.inodes[tp].inode.link_count++;
+        }
+        if (exists)
+            pending.inodes[tp].inode.link_count--;
+    }
+    if (ns_touch(&pending, fs, si, now, 0) == -1 ||
+        ns_touch(&pending, fs, fp, now, 1) == -1 ||
+        ns_touch(&pending, fs, tp, now, 1) == -1)
+        return -1;
+    return ns_store(fs, &pending, 0, NULL);
+}
+int fs_checkpoint_export(const FsContext *view, FsContext *output,
+                            uint64_t transaction, int registry)
+{
+    if (view == NULL || output == NULL || transaction == 0 ||
+        transaction == UINT64_MAX || view->last_transaction_id != transaction ||
+        view->writeback != NULL)
+        return ns_error(EINVAL);
+    FsContext pending = {0};
+    pending.fd = output->fd;
+    pending.allocator = output->allocator;
+    pending.next_file_id = output->next_file_id;
+    pending.next_page_id = output->next_page_id;
+    pending.next_transaction_id = transaction + 1;
+    uint64_t first = pending.next_page_id;
+    unsigned char payload[FS_PAYLOAD_SIZE];
+    fs_put_u64_le(payload, 1);
+    size_t slot;
+    if (ns_emit(&pending, transaction, RECORD_KIND_CHECKPOINT, 0, 0, 0,
+                 payload, 8, &slot) == -1)
+        return -1;
+    for (size_t i = 0; i < view->inode_count; i++) {
+        FsInode inode = view->inodes[i].inode;
+        if (inode.link_count == 0)
+            continue;
+        if (inode.type != FS_TYPE_DIRECTORY) {
+            size_t pages = inode.size == 0 ? 0 :
+                           (size_t)(1 + (inode.size - 1) / FS_PAYLOAD_SIZE);
+            if (pages > FS_MAX_DATA_ENTRIES - pending.data_entry_count)
+                return ns_error(ENOSPC);
+            for (size_t page = 0; page < pages; page++) {
+                uint64_t start = (uint64_t)page * FS_PAYLOAD_SIZE;
+                size_t length = (size_t)(inode.size - start), count;
+                if (length > FS_PAYLOAD_SIZE)
+                    length = FS_PAYLOAD_SIZE;
+                if (fs_disk_read(view, inode.file_id, start, payload, length, &count) == -1 ||
+                    count != length)
+                    return ns_error(EIO);
+                FsDataEntry entry = {0};
+                entry.file_id = inode.file_id;
+                entry.file_version = inode.file_version;
+                entry.file_page_index = (uint32_t)page;
+                entry.page_id = pending.next_page_id;
+                if (ns_emit(&pending, transaction, RECORD_KIND_FILE_DATA,
+                    inode.file_id, inode.file_version, (uint32_t)page,
+                    payload, (uint32_t)length, &entry.header_slot) == -1)
+                    return -1;
+                pending.data_entries[pending.data_entry_count++] = entry;
+            }
+        }
+        FsInodeEntry *entry = &pending.inodes[pending.inode_count++];
+        entry->inode = inode;
+        if (fs_encode_inode(&inode, payload) == -1 ||
+            ns_emit(&pending, transaction, RECORD_KIND_INODE, inode.file_id,
+                     inode.file_version, 0, payload, INODE_ENCODED_SIZE,
+                     &entry->header_slot) == -1)
+            return -1;
+    }
+    for (size_t i = 0; i < view->dir_entry_count; i++) {
+        FsDirectoryEntry *entry = &pending.dir_entries[pending.dir_entry_count++];
+        entry->entry = view->dir_entries[i].entry;
+        size_t parent;
+        if (fs_find_inode(&pending, entry->entry.parent_id, &parent) == -1 ||
+            fs_encode_dir_entry(&entry->entry, payload) == -1 ||
+            ns_emit(&pending, transaction, RECORD_KIND_DIR_ENTRY,
+                entry->entry.parent_id, pending.inodes[parent].inode.file_version,
+                0, payload, FS_DIR_ENTRY_ENCODED_SIZE, &entry->header_slot) == -1)
+            return -1;
+    }
+    if (registry)
+        for (size_t i = 0; i < view->snapshot_count; i++) {
+            const FsSnapshot *snapshot = &view->snapshots[i];
+            memset(payload, 0, FS_SNAPSHOT_ENCODED_SIZE);
+            fs_put_u64_le(payload, snapshot->transaction_id);
+            fs_put_u64_le(payload + 8, snapshot->created_at);
+            fs_put_u32_le(payload + 16, snapshot->name_length);
+            memcpy(payload + 24, snapshot->name, snapshot->name_length);
+            if (ns_emit(&pending, transaction, RECORD_KIND_SNAPSHOT_REF,
+                0, 0, 0, payload, FS_SNAPSHOT_ENCODED_SIZE, &slot) == -1)
+                return -1;
+            pending.snapshots[pending.snapshot_count++] = *snapshot;
+        }
+    if (commit_pending(&pending, NULL, first, transaction) == -1)
+        return -1;
+    *output = pending;
+    return 0;
+}
diff --git a/tools/fs_maint.c b/tools/fs_maint.c
--- a/tools/fs_maint.c
+++ b/tools/fs_maint.c
@@ -260,16 +260,137 @@
     *garbage = occupied - count;
     return 0;
 }
+static int same_view(const FsContext *a, const FsContext *b)
+{
+    if (a->dir_entry_count != b->dir_entry_count)
+        return fail_image();
+    size_t linked = 0;
+    unsigned char x[FS_PAYLOAD_SIZE], y[FS_PAYLOAD_SIZE];
+    for (size_t i = 0; i < a->inode_count; i++) {
+        const FsInode *inode = &a->inodes[i].inode;
+        if (inode->link_count == 0)
+            continue;
+        linked++;
+        size_t index;
+        if (fs_find_inode(b, inode->file_id, &index) == -1 ||
+            memcmp(inode, &b->inodes[index].inode, sizeof(*inode)) != 0)
+            return fail_image();
+        if (inode->type == FS_TYPE_DIRECTORY)
+            continue;
+        for (uint64_t offset = 0; offset < inode->size;) {
+            size_t amount = (size_t)(inode->size - offset), nx, ny;
+            if (amount > sizeof(x))
+                amount = sizeof(x);
+            if (fs_disk_read(a, inode->file_id, offset, x, amount, &nx) == -1 ||
+                fs_disk_read(b, inode->file_id, offset, y, amount, &ny) == -1 ||
+                nx != amount || ny != amount || memcmp(x, y, amount) != 0)
+                return fail_image();
+            offset += amount;
+        }
+    }
+    if (linked != b->inode_count)
+        return fail_image();
+    for (size_t i = 0; i < a->dir_entry_count; i++) {
+        const FsDirEntry *entry = &a->dir_entries[i].entry;
+        size_t index;
+        if (fs_find_dir_entry(b, entry->parent_id, entry->name,
+             entry->name_length, &index) == -1 ||
+            b->dir_entries[index].entry.target_id != entry->target_id)
+            return fail_image();
+    }
+    return 0;
+}
+static int prune_image(int source, int destination, const FsContext *original,
+                         size_t *kept, size_t *garbage)
+{
+    int mapped = ubi_detect(source);
+    if (mapped == -1 || (mapped && copy_image(source, destination) == -1) ||
+        (!mapped && ftruncate(destination, FLASH_IMAGE_SIZE) == -1))
+        return -1;
+    for (size_t block = 0; block < FLASH_BLOCK_COUNT; block++)
+        if (flash_erase_block(destination, block) == -1)
+            return -1;
+    unsigned char page[FLASH_PAGE_SIZE];
+    for (size_t slot = 0; slot < FLASH_PAGE_COUNT; slot++) {
+        if (slot >= FLASH_PAGES_PER_BLOCK &&
+            slot < FLASH_PAGE_COUNT - FLASH_PAGES_PER_BLOCK)
+            continue;
+        if (flash_read_page(source, slot, page) == -1)
+            return -1;
+        if (slot == 0 && fs_encode_watermark(page, original->next_file_id,
+              original->next_page_id, original->next_transaction_id) == -1)
+            return -1;
+        size_t byte = 0;
+        while (byte < sizeof(page) && page[byte] == 0xFF)
+            byte++;
+        if (byte != sizeof(page) && flash_program_page(destination, slot, page) == -1)
+            return -1;
+    }
+    FsContext output = {0};
+    output.fd = destination;
+    output.next_file_id = original->next_file_id;
+    output.next_page_id = original->next_page_id;
+    if (fs_allocator_init_fresh(destination, &output.allocator) == -1)
+        return -1;
+    size_t order[FS_MAX_SNAPSHOTS];
+    for (size_t i = 0; i < original->snapshot_count; i++) {
+        size_t j = i;
+        while (j > 0 && original->snapshots[order[j - 1]].transaction_id >
+                       original->snapshots[i].transaction_id) {
+            order[j] = order[j - 1];
+            j--;
+        }
+        order[j] = i;
+    }
+    uint64_t previous = 0;
+    for (size_t i = 0; i < original->snapshot_count; i++) {
+        const FsSnapshot *snapshot = &original->snapshots[order[i]];
+        if (snapshot->transaction_id == previous)
+            continue;
+        FsContext view;
+        if (fs_open_snapshot(source, snapshot->name, &view) == -1 ||
+            fs_checkpoint_export(&view, &output, view.last_transaction_id, 0) == -1)
+            return -1;
+        previous = snapshot->transaction_id;
+    }
+    if (fs_checkpoint_export(original, &output, original->last_transaction_id, 1) == -1)
+        return -1;
+    size_t occupied = 0;
+    *kept = 0;
+    for (size_t slot = FLASH_PAGES_PER_BLOCK;
+         slot < FLASH_PAGE_COUNT - FLASH_PAGES_PER_BLOCK; slot++) {
+        if (output.allocator.state[slot] != FS_PAGE_FREE)
+            (*kept)++;
+        if (original->allocator.state[slot] != FS_PAGE_FREE)
+            occupied++;
+    }
+    *garbage = occupied > *kept ? occupied - *kept : 0;
+    FsContext verified;
+    if (fs_mount(destination, &verified) == -1 || same_view(original, &verified) == -1 ||
+        verified.snapshot_count != original->snapshot_count)
+        return -1;
+    for (size_t i = 0; i < original->snapshot_count; i++) {
+        const FsSnapshot *snapshot = &original->snapshots[i];
+        FsContext before, after;
+        if (fs_open_snapshot(source, snapshot->name, &before) == -1 ||
+            fs_open_snapshot(destination, snapshot->name, &after) == -1 ||
+            same_view(&before, &after) == -1)
+            return -1;
+    }
+    return 0;
+}
+
 int main(int argc, char **argv)
 {
     if (argc != 4 ||
         (strcmp(argv[1], "backup") != 0 && strcmp(argv[1], "restore") != 0 &&
-         strcmp(argv[1], "gc") != 0)) {
-        fprintf(stderr, "Usage: %s <backup|restore|gc> <source-image> <new-image>\n",
+         strcmp(argv[1], "gc") != 0 && strcmp(argv[1], "prune") != 0)) {
+        fprintf(stderr, "Usage: %s <backup|restore|gc|prune> <source-image> <new-image>\n",
                 argv[0]);
         return 1;
     }
-    int collecting = strcmp(argv[1], "gc") == 0;
+    int pruning = strcmp(argv[1], "prune") == 0;
+    int collecting = pruning || strcmp(argv[1], "gc") == 0;
     int source = open(argv[2], O_RDONLY | O_CLOEXEC);
     if (source == -1) {
         perror("Opening source");
@@ -305,7 +426,8 @@
     }
     temporary_created = 1;
     size_t kept = 0, garbage = 0;
-    int copied = collecting ?
+    int copied = pruning ?
+        prune_image(source, destination, &original, &kept, &garbage) : collecting ?
         compact_image(source, destination, &original, &kept, &garbage) :
         copy_image(source, destination);
     if (copied == -1 || sync_fd(destination) == -1 ||
@@ -317,11 +439,11 @@
     if (fs_mount(destination, &verified) == -1 ||
         verified.last_transaction_id != original.last_transaction_id ||
         verified.next_file_id != original.next_file_id ||
-        verified.next_page_id != original.next_page_id ||
+        (!pruning && verified.next_page_id != original.next_page_id) ||
         verified.next_transaction_id != original.next_transaction_id ||
-        verified.inode_count != original.inode_count ||
+        (!pruning && verified.inode_count != original.inode_count) ||
         verified.dir_entry_count != original.dir_entry_count ||
-        verified.data_entry_count != original.data_entry_count ||
+        (!pruning && verified.data_entry_count != original.data_entry_count) ||
         verified.snapshot_count != original.snapshot_count) {
         fprintf(stderr, "Destination verification failed\n");
         goto cleanup;
@@ -346,8 +468,8 @@
         goto cleanup;
     }
     if (collecting)
-        printf("GC: kept %zu committed records, reclaimed %zu garbage pages, "
-               "%zu free pages. Output: %s\n", kept, garbage,
+        printf("%s: kept %zu records, reclaimed %zu pages, "
+               "%zu free pages. Output: %s\n", pruning ? "Prune" : "GC", kept, garbage,
                (size_t)(FLASH_PAGE_COUNT - 2 * FLASH_PAGES_PER_BLOCK) - kept,
                argv[3]);
     else
diff --git a/tools/ubifs_mount.c b/tools/ubifs_mount.c
--- a/tools/ubifs_mount.c
+++ b/tools/ubifs_mount.c
@@ -54,14 +54,17 @@
 {
     uint64_t id;
     FsInode inode;
-    if (identify(path, fi, &id) == -1 || fs_stat(&mounted, id, &inode) == -1)
+    if ((fi != NULL && fi->fh != 0 ? identify(path, fi, &id) :
+         fs_lookup_path_follow(&mounted, path, 0, &id)) == -1 ||
+        fs_stat(&mounted, id, &inode) == -1)
         return -errno;
     if (inode.size > INT64_MAX)
         return -EOVERFLOW;
     memset(st, 0, sizeof(*st));
     st->st_ino = (ino_t)inode.file_id;
     st->st_mode = (mode_t)inode.permissions |
-                  (inode.type == FS_TYPE_DIRECTORY ? S_IFDIR : S_IFREG);
+                  (inode.type == FS_TYPE_DIRECTORY ? S_IFDIR :
+                   inode.type == FS_TYPE_SYMLINK ? S_IFLNK : S_IFREG);
     st->st_nlink = (nlink_t)inode.link_count;
     st->st_uid = (uid_t)inode.uid;
     st->st_gid = (gid_t)inode.gid;
@@ -191,6 +194,8 @@
                       (const unsigned char *)buffer, size,
                       now_seconds(), &count) == -1)
         return -errno;
+    if (fi != NULL && (fi->flags & (O_SYNC | O_DSYNC)) && fs_sync(&mounted) == -1)
+        return -errno;
     return (int)count;
 }
 static int demo_truncate(const char *path, off_t size, struct fuse_file_info *fi)
@@ -240,8 +245,96 @@
     config->negative_timeout = 0;
     return &mounted;
 }
+static int demo_unlink(const char *path)
+{
+    uint64_t parent;
+    const char *name;
+    int result = split_parent(path, &parent, &name);
+    if (result)
+        return result;
+    return fs_unlink(&mounted, parent, name, now_seconds()) == -1 ? -errno : 0;
+}
+static int demo_rmdir(const char *path)
+{
+    uint64_t parent;
+    const char *name;
+    int result = split_parent(path, &parent, &name);
+    if (result)
+        return result;
+    return fs_rmdir(&mounted, parent, name, now_seconds()) == -1 ? -errno : 0;
+}
+static int demo_link(const char *from, const char *to)
+{
+    uint64_t id, parent;
+    const char *name;
+    if (fs_lookup_path_follow(&mounted, from, 0, &id) == -1)
+        return -errno;
+    int result = split_parent(to, &parent, &name);
+    if (result)
+        return result;
+    return fs_link(&mounted, id, parent, name, now_seconds()) == -1 ? -errno : 0;
+}
+static int demo_symlink(const char *target, const char *path)
+{
+    uint64_t parent, id;
+    const char *name;
+    int result = split_parent(path, &parent, &name);
+    if (result)
+        return result;
+    struct fuse_context *context = fuse_get_context();
+    return fs_symlink(&mounted, parent, name, target, context->uid,
+               context->gid, now_seconds(), &id) == -1 ? -errno : 0;
+}
+static int demo_readlink(const char *path, char *buffer, size_t size)
+{
+    if (size == 0)
+        return -EINVAL;
+    uint64_t id;
+    size_t length;
+    if (fs_lookup_path_follow(&mounted, path, 0, &id) == -1 ||
+        fs_readlink(&mounted, id, buffer, size - 1, &length) == -1)
+        return -errno;
+    buffer[length] = '\0';
+    return 0;
+}
+static int demo_rename(const char *from, const char *to, unsigned int flags)
+{
+    if (flags & ~1U)
+        return -EINVAL;
+    uint64_t from_parent, to_parent, id;
+    const char *from_name, *to_name;
+    int result = split_parent(from, &from_parent, &from_name);
+    if (result)
+        return result;
+    result = split_parent(to, &to_parent, &to_name);
+    if (result)
+        return result;
+    if (flags & 1U) {
+        if (fs_lookup_path_follow(&mounted, to, 0, &id) == 0)
+            return -EEXIST;
+        if (errno != ENOENT)
+            return -errno;
+    }
+    return fs_rename(&mounted, from_parent, from_name, to_parent,
+                     to_name, now_seconds()) == -1 ? -errno : 0;
+}
+static int demo_flush(const char *path, struct fuse_file_info *fi)
+{
+    (void)path;
+    (void)fi;
+    return fs_sync(&mounted) == -1 ? -errno : 0;
+}
+
 static const struct fuse_operations operations = {
     .init = demo_init,
+    .unlink = demo_unlink,
+    .rmdir = demo_rmdir,
+    .rename = demo_rename,
+    .link = demo_link,
+    .symlink = demo_symlink,
+    .readlink = demo_readlink,
+    .flush = demo_flush,
+    .release = demo_flush,
     .getattr = demo_getattr,
     .readdir = demo_readdir,
     .open = demo_open,
@@ -278,13 +371,18 @@
         close(fd);
         return 1;
     }
+    if (!snapshot && fs_set_writeback(&mounted, 1) == -1) {
+        perror("Enabling filesystem write-back");
+        close(fd);
+        return 1;
+    }
     char *arguments[] = {
         argv[0], "-f", "-s", "-o",
         snapshot ? "default_permissions,ro" : "default_permissions",
         argv[2], NULL
     };
     int result = fuse_main(6, arguments, &operations, &mounted);
-    if (fs_sync(&mounted) == -1) {
+    if ((snapshot ? fs_sync(&mounted) : fs_set_writeback(&mounted, 0)) == -1) {
         perror("Syncing image");
         result = 1;
     }
diff --git a/src/fs_extensions.c b/src/fs_extensions.c
new file mode 100644
--- /dev/null
+++ b/src/fs_extensions.c
@@ -0,0 +1,292 @@
+#define _POSIX_C_SOURCE 200809L
+#include "../include/fs_core.h"
+#include <errno.h>
+#include <stdlib.h>
+#include <string.h>
+#define CACHE_FILES 8
+#define CACHE_BYTES FLASH_IMAGE_SIZE
+typedef struct DirtyFile {
+    uint64_t id, now;
+    size_t length, low, high;
+    unsigned char *data;
+} DirtyFile;
+struct FsWriteback {
+    DirtyFile files[CACHE_FILES];
+    size_t bytes;
+};
+static int error(int value)
+{
+    errno = value;
+    return -1;
+}
+static DirtyFile *dirty(const FsContext *fs, uint64_t id)
+{
+    if (fs == NULL || fs->writeback == NULL || fs->read_only)
+        return NULL;
+    for (size_t i = 0; i < CACHE_FILES; i++)
+        if (fs->writeback->files[i].id == id)
+            return &fs->writeback->files[i];
+    return NULL;
+}
+int fs_sync(FsContext *fs)
+{
+    if (fs == NULL)
+        return error(EINVAL);
+    if (fs->fd < 0)
+        return error(EBADF);
+    if (fs->recovery_required)
+        return error(EIO);
+    if (fs->read_only)
+        return 0;
+    if (fs->writeback != NULL)
+        for (size_t i = 0; i < CACHE_FILES; i++) {
+            DirtyFile *entry = &fs->writeback->files[i];
+            if (entry->id == 0)
+                continue;
+            size_t written;
+            if (fs_commit_write(fs, entry->id, entry->low, entry->data + entry->low,
+                                 entry->high - entry->low,
+                                 entry->now, &written) == -1)
+                return -1;
+            if (written != entry->high - entry->low)
+                return error(EIO);
+            fs->writeback->bytes -= entry->length;
+            free(entry->data);
+            *entry = (DirtyFile){0};
+        }
+    return fs_device_sync(fs);
+}
+int fs_set_writeback(FsContext *fs, int enabled)
+{
+    if (fs == NULL)
+        return error(EINVAL);
+    if (fs->fd < 0)
+        return error(EBADF);
+    if (fs->read_only || fs->recovery_required)
+        return error(EROFS);
+    if (!enabled) {
+        if (fs_sync(fs) == -1)
+            return -1;
+        free(fs->writeback);
+        fs->writeback = NULL;
+    } else if (fs->writeback == NULL) {
+        fs->writeback = calloc(1, sizeof(*fs->writeback));
+        if (fs->writeback == NULL)
+            return -1;
+    }
+    return 0;
+}
+int fs_stat(const FsContext *fs, uint64_t id, FsInode *inode)
+{
+    if (fs_disk_stat(fs, id, inode) == -1)
+        return -1;
+    DirtyFile *entry = dirty(fs, id);
+    if (entry != NULL) {
+        inode->size = entry->length;
+        inode->mtime = entry->now;
+        inode->ctime = entry->now;
+    }
+    return 0;
+}
+int fs_read_file(const FsContext *fs, uint64_t id, uint64_t offset,
+                   unsigned char *buffer, size_t length, size_t *read_count)
+{
+    if (fs == NULL || read_count == NULL || (length && buffer == NULL))
+        return error(EINVAL);
+    *read_count = 0;
+    if (fs->fd < 0)
+        return error(EBADF);
+    DirtyFile *entry = dirty(fs, id);
+    if (entry == NULL)
+        return fs_disk_read(fs, id, offset, buffer, length, read_count);
+    if (offset >= entry->length || length == 0)
+        return 0;
+    size_t amount = entry->length - (size_t)offset;
+    if (amount > length)
+        amount = length;
+    memcpy(buffer, entry->data + (size_t)offset, amount);
+    *read_count = amount;
+    return 0;
+}
+int fs_write_file(FsContext *fs, uint64_t id, uint64_t offset,
+                    const unsigned char *buffer, size_t length,
+                    uint64_t now, size_t *written)
+{
+    if (fs == NULL || written == NULL || (length && buffer == NULL))
+        return error(EINVAL);
+    *written = 0;
+    if (fs->fd < 0)
+        return error(EBADF);
+    if (fs->read_only || fs->recovery_required)
+        return error(EROFS);
+    FsInode inode;
+    if (fs_stat(fs, id, &inode) == -1)
+        return -1;
+    if (inode.type != FS_TYPE_REGULAR)
+        return error(inode.type == FS_TYPE_DIRECTORY ? EISDIR : EINVAL);
+    if (!length)
+        return 0;
+    if (offset > UINT64_MAX - length)
+        return error(EOVERFLOW);
+    if (fs->writeback == NULL)
+        return fs_commit_write(fs, id, offset, buffer, length, now, written);
+    uint64_t end = offset + length;
+    uint64_t total = inode.size > end ? inode.size : end;
+    if (total > CACHE_BYTES)
+        return error(EFBIG);
+    DirtyFile *entry = dirty(fs, id);
+    size_t previous = entry == NULL ? 0 : entry->length;
+    size_t slot = 0;
+    while (slot < CACHE_FILES && fs->writeback->files[slot].id != 0)
+        slot++;
+    if (fs->writeback->bytes - previous + (size_t)total > CACHE_BYTES ||
+        (entry == NULL && slot == CACHE_FILES)) {
+        if (fs_sync(fs) == -1)
+            return -1;
+        entry = NULL;
+        previous = 0;
+        slot = 0;
+        if (fs_disk_stat(fs, id, &inode) == -1)
+            return -1;
+    }
+    unsigned char *data = calloc(1, (size_t)total);
+    if (data == NULL)
+        return -1;
+    if (entry != NULL)
+        memcpy(data, entry->data, entry->length);
+    else if (inode.size != 0) {
+        size_t count;
+        if (fs_disk_read(fs, id, 0, data, (size_t)inode.size, &count) == -1 ||
+            count != inode.size) {
+            free(data);
+            return error(EIO);
+        }
+    }
+    memcpy(data + (size_t)offset, buffer, length);
+    if (entry == NULL)
+        entry = &fs->writeback->files[slot];
+    size_t low = (size_t)offset, high = (size_t)end;
+    if (entry->id != 0) {
+        if (entry->low < low) low = entry->low;
+        if (entry->high > high) high = entry->high;
+    }
+    free(entry->data);
+    *entry = (DirtyFile){id, now, (size_t)total, low, high, data};
+    fs->writeback->bytes += (size_t)total - previous;
+    *written = length;
+    return 0;
+}
+int fs_truncate_file(FsContext *fs, uint64_t id, uint64_t size, uint64_t now)
+{
+    if (fs_sync(fs) == -1)
+        return -1;
+    return fs_commit_truncate(fs, id, size, now);
+}
+int fs_readlink(const FsContext *fs, uint64_t id, char *buffer,
+                  size_t capacity, size_t *length)
+{
+    if (length == NULL || (capacity && buffer == NULL))
+        return error(EINVAL);
+    *length = 0;
+    FsInode inode;
+    if (fs_disk_stat(fs, id, &inode) == -1)
+        return -1;
+    if (inode.type != FS_TYPE_SYMLINK)
+        return error(EINVAL);
+    return fs_disk_read(fs, id, 0, (unsigned char *)buffer, capacity, length);
+}
+int fs_lookup_path_follow(const FsContext *fs, const char *path,
+                            int follow_final, uint64_t *id)
+{
+    if (fs == NULL || path == NULL || id == NULL || path[0] != '/')
+        return error(EINVAL);
+    if (strlen(path) >= 4096)
+        return error(ENAMETOOLONG);
+    char todo[4096];
+    strcpy(todo, path);
+    uint64_t current = 1;
+    unsigned int followed = 0;
+    for (;;) {
+        char *start = todo;
+        while (*start == '/')
+            start++;
+        if (*start == '\0') {
+            *id = current;
+            return 0;
+        }
+        FsInode directory;
+        if (fs_disk_stat(fs, current, &directory) == -1)
+            return -1;
+        if (directory.type != FS_TYPE_DIRECTORY)
+            return error(ENOTDIR);
+        char *end = start;
+        while (*end && *end != '/')
+            end++;
+        size_t length = (size_t)(end - start);
+        if (length > FS_NAME_MAX)
+            return error(ENAMETOOLONG);
+        int separator = *end == '/';
+        char name[FS_NAME_MAX + 1];
+        memcpy(name, start, length);
+        name[length] = '\0';
+        while (*end == '/')
+            end++;
+        char rest[4096];
+        strcpy(rest, end);
+        if (strcmp(name, ".") == 0) {
+            strcpy(todo, rest);
+            continue;
+        }
+        if (strcmp(name, "..") == 0) {
+            if (current != 1) {
+                uint64_t parent = 0;
+                size_t matches = 0;
+                for (size_t i = 0; i < fs->dir_entry_count; i++)
+                    if (fs->dir_entries[i].entry.target_id == current) {
+                        parent = fs->dir_entries[i].entry.parent_id;
+                        matches++;
+                    }
+                if (matches != 1 || parent == 0)
+                    return error(EIO);
+                current = parent;
+            }
+            strcpy(todo, rest);
+            continue;
+        }
+        uint64_t child;
+        if (fs_lookup_child(fs, current, name, length, &child) == -1)
+            return -1;
+        FsInode inode;
+        if (fs_disk_stat(fs, child, &inode) == -1)
+            return -1;
+        if (inode.type == FS_TYPE_SYMLINK &&
+            (follow_final || *rest || separator)) {
+            if (++followed > 40)
+                return error(ELOOP);
+            char target[4096];
+            size_t used;
+            if (fs_readlink(fs, child, target, sizeof(target) - 1, &used) == -1)
+                return -1;
+            if (used == 0 || used >= sizeof(target))
+                return error(ENAMETOOLONG);
+            target[used] = '\0';
+            if (used + (*rest || separator ? 1 : 0) + strlen(rest) >= sizeof(todo))
+                return error(ENAMETOOLONG);
+            strcpy(todo, target);
+            if (*rest || separator)
+                strcat(todo, "/");
+            strcat(todo, rest);
+            if (target[0] == '/')
+                current = 1;
+            continue;
+        }
+        if (separator && inode.type != FS_TYPE_DIRECTORY)
+            return error(ENOTDIR);
+        current = child;
+        strcpy(todo, rest);
+    }
+}
+int fs_lookup_path(const FsContext *fs, const char *path, uint64_t *id)
+{
+    return fs_lookup_path_follow(fs, path, 1, id);
+}
diff --git a/tests/test_features.c b/tests/test_features.c
new file mode 100644
--- /dev/null
+++ b/tests/test_features.c
@@ -0,0 +1,197 @@
+#define _POSIX_C_SOURCE 200809L
+#include "../include/fs_core.h"
+#include "../include/ubi.h"
+#include <errno.h>
+#include <fcntl.h>
+#include <stdio.h>
+#include <stdlib.h>
+#include <string.h>
+#include <unistd.h>
+#define CHECK(x) do { if (!(x)) { fprintf(stderr,"FAIL %d: %s errno=%d\n",__LINE__,#x,errno); exit(1); } } while (0)
+static void contents(const FsContext *fs, uint64_t id, const char *expected)
+{
+    unsigned char buffer[100];
+    size_t length;
+    CHECK(fs_read_file(fs,id,0,buffer,sizeof(buffer),&length)==0);
+    CHECK(length==strlen(expected) && memcmp(buffer,expected,length)==0);
+}
+static int open_image(const char *name, FsContext *fs)
+{
+    int fd=open(name,O_RDWR);
+    CHECK(fd>=0 && fs_mount(fd,fs)==0);
+    return fd;
+}
+static void cache_and_links(const char *name)
+{
+    FsContext fs, disk, snapshot;
+    int fd=open_image(name,&fs);
+    uint64_t id, other;
+    size_t count;
+    CHECK(fs_create_file(&fs,1,"notes",5,0644,1,1,1,&id)==0);
+    CHECK(fs_set_writeback(&fs,1)==0);
+    UbiStats before, after;
+    ubi_get_stats(&before);
+    CHECK(fs_write_file(&fs,id,0,(const unsigned char *)"ABC",3,2,&count)==0 && count==3);
+    CHECK(fs_write_file(&fs,id,3,(const unsigned char *)"DE",2,3,&count)==0);
+    CHECK(fs_write_file(&fs,id,1,(const unsigned char *)"b",1,4,&count)==0);
+    contents(&fs,id,"AbCDE");
+    FsInode inode;
+    CHECK(fs_stat(&fs,id,&inode)==0 && inode.size==5);
+    ubi_get_stats(&after);
+    CHECK(before.page_programs==after.page_programs);
+    CHECK(fs_mount(fd,&disk)==0);
+    contents(&disk,id,"");
+    CHECK(fs_snapshot_create(&fs,"before",5)==0);
+    CHECK(fs_open_snapshot(fd,"before",&snapshot)==0);
+    contents(&snapshot,id,"AbCDE");
+    CHECK(fs_link(&fs,id,1,"alias",6)==0);
+    CHECK(fs_stat(&fs,id,&inode)==0 && inode.link_count==2);
+    CHECK(fs_rename(&fs,1,"notes",1,"alias",6)==0);
+    CHECK(fs_lookup_path(&fs,"/notes",&other)==0 && other==id);
+    CHECK(fs_lookup_path(&fs,"/alias",&other)==0 && other==id);
+    CHECK(fs_write_file(&fs,id,0,(const unsigned char *)"NEW",3,7,&count)==0);
+    contents(&fs,other,"NEWDE");
+    CHECK(fs_unlink(&fs,1,"notes",8)==0);
+    CHECK(fs_lookup_path(&fs,"/notes",&other)==-1 && errno==ENOENT);
+    contents(&fs,id,"NEWDE");
+    CHECK(fs_unlink(&fs,1,"alias",9)==0);
+    CHECK(fs_stat(&fs,id,&inode)==0 && inode.link_count==0);
+    contents(&fs,id,"NEWDE");
+    CHECK(fs_write_file(&fs,id,0,(const unsigned char *)"OPEN",4,10,&count)==0);
+    CHECK(fs_sync(&fs)==0);
+    contents(&fs,id,"OPENE");
+    CHECK(fs_set_writeback(&fs,0)==0);
+    CHECK(fs_mount(fd,&disk)==0);
+    CHECK(fs_lookup_path(&disk,"/alias",&other)==-1 && errno==ENOENT);
+    CHECK(fs_open_snapshot(fd,"before",&snapshot)==0);
+    contents(&snapshot,id,"AbCDE");
+    CHECK(close(fd)==0);
+}
+static void namespace_and_symlinks(const char *name)
+{
+    FsContext fs, disk;
+    int fd=open_image(name,&fs);
+    uint64_t dir, file, sym, absolute, loop, id;
+    size_t count;
+    CHECK(fs_mkdir(&fs,1,"dir",3,0755,1,1,1,&dir)==0);
+    CHECK(fs_create_file(&fs,dir,"x",1,0644,1,1,2,&file)==0);
+    CHECK(fs_write_file(&fs,file,0,(const unsigned char *)"value",5,3,&count)==0);
+    CHECK(fs_symlink(&fs,1,"relative","dir/x",1,1,4,&sym)==0);
+    CHECK(fs_symlink(&fs,1,"absolute","/dir/x",1,1,5,&absolute)==0);
+    CHECK(fs_lookup_path(&fs,"/relative",&id)==0 && id==file);
+    CHECK(fs_lookup_path(&fs,"/absolute",&id)==0 && id==file);
+    CHECK(fs_lookup_path_follow(&fs,"/relative",0,&id)==0 && id==sym);
+    char target[64]={0};
+    CHECK(fs_readlink(&fs,sym,target,sizeof(target),&count)==0);
+    CHECK(count==5 && memcmp(target,"dir/x",5)==0);
+    CHECK(fs_link(&fs,dir,1,"bad",6)==-1 && errno==EPERM);
+    CHECK(fs_rmdir(&fs,1,"dir",6)==-1 && errno==ENOTEMPTY);
+    CHECK(fs_rename(&fs,1,"dir",dir,"cycle",6)==-1 && errno==EINVAL);
+    CHECK(fs_symlink(&fs,1,"loop","loop",1,1,7,&loop)==0);
+    CHECK(fs_lookup_path(&fs,"/loop",&id)==-1 && errno==ELOOP);
+    CHECK(fs_lookup_path(&fs,"/relative/",&id)==-1 && errno==ENOTDIR);
+    CHECK(fs_rename(&fs,dir,"x",1,"moved",8)==0);
+    CHECK(fs_lookup_path(&fs,"/moved",&id)==0 && id==file);
+    CHECK(fs_lookup_path(&fs,"/relative",&id)==-1 && errno==ENOENT);
+    CHECK(fs_rmdir(&fs,1,"dir",9)==0);
+    CHECK(fs_unlink(&fs,1,"relative",10)==0);
+    contents(&fs,file,"value");
+    CHECK(fs_create_file(&fs,1,"victim",6,0644,1,1,11,&id)==0);
+    CHECK(fs_rename(&fs,1,"moved",1,"victim",12)==0);
+    CHECK(fs_lookup_path(&fs,"/victim",&id)==0 && id==file);
+    CHECK(fs_mount(fd,&disk)==0);
+    CHECK(fs_lookup_path(&disk,"/victim",&id)==0 && id==file);
+    contents(&disk,id,"value");
+    CHECK(fs_lookup_path_follow(&disk,"/absolute",0,&id)==0 && id==absolute);
+    uint64_t left, right, sub, victim;
+    CHECK(fs_mkdir(&fs,1,"left",4,0755,1,1,13,&left)==0);
+    CHECK(fs_mkdir(&fs,1,"right",5,0755,1,1,13,&right)==0);
+    CHECK(fs_mkdir(&fs,left,"sub",3,0755,1,1,13,&sub)==0);
+    CHECK(fs_mkdir(&fs,right,"victim",6,0755,1,1,13,&victim)==0);
+    CHECK(fs_rename(&fs,left,"sub",right,"victim",14)==0);
+    FsInode inode;
+    CHECK(fs_stat(&fs,left,&inode)==0 && inode.link_count==2);
+    CHECK(fs_stat(&fs,right,&inode)==0 && inode.link_count==3);
+    CHECK(fs_lookup_path(&fs,"/right/victim/..",&id)==0 && id==right);
+    CHECK(fs_mount(fd,&disk)==0);
+    CHECK(fs_lookup_path(&disk,"/right/victim",&id)==0 && id==sub);
+    CHECK(close(fd)==0);
+}
+static void pressure(const char *name)
+{
+    FsContext fs, disk;
+    int fd=open_image(name,&fs);
+    uint64_t ids[9];
+    for(size_t i=0;i<9;i++) {
+        char name[16];
+        snprintf(name,sizeof(name),"f%zu",i);
+        CHECK(fs_create_file(&fs,1,name,strlen(name),0644,1,1,1,&ids[i])==0);
+    }
+    CHECK(fs_set_writeback(&fs,1)==0);
+    UbiStats before, after;
+    ubi_get_stats(&before);
+    size_t written;
+    for(size_t i=0;i<8;i++)
+        CHECK(fs_write_file(&fs,ids[i],0,(const unsigned char *)"x",1,2,&written)==0);
+    ubi_get_stats(&after);
+    CHECK(before.page_programs==after.page_programs);
+    CHECK(fs_write_file(&fs,ids[8],0,(const unsigned char *)"y",1,2,&written)==0);
+    ubi_get_stats(&after);
+    CHECK(after.page_programs>before.page_programs);
+    CHECK(fs_mount(fd,&disk)==0);
+    contents(&disk,ids[0],"x");
+    contents(&disk,ids[8],"");
+    CHECK(fs_set_writeback(&fs,0)==0);
+    CHECK(fs_mount(fd,&disk)==0);
+    contents(&disk,ids[8],"y");
+    CHECK(close(fd)==0);
+}
+static void retention_capacity(const char *name)
+{
+    FsContext fs;
+    int fd=open_image(name,&fs);
+    uint64_t id;
+    size_t count;
+    CHECK(fs_create_file(&fs,1,"big",3,0644,1,1,1,&id)==0);
+    size_t length=64*FS_PAYLOAD_SIZE;
+    unsigned char *data=malloc(length);
+    CHECK(data!=NULL);
+    memset(data,'A',length);
+    CHECK(fs_write_file(&fs,id,0,data,length,2,&count)==0);
+    free(data);
+    CHECK(fs_snapshot_create(&fs,"one",3)==0);
+    CHECK(fs_write_file(&fs,id,0,(const unsigned char *)"B",1,4,&count)==0);
+    CHECK(fs_snapshot_create(&fs,"two",5)==0);
+    CHECK(fs_write_file(&fs,id,1,(const unsigned char *)"C",1,6,&count)==0);
+    CHECK(close(fd)==0);
+}
+static void resume_pruned(const char *name)
+{
+    FsContext fs, disk;
+    int fd=open_image(name,&fs);
+    uint64_t id, created, expected=fs.next_file_id;
+    size_t count;
+    CHECK(fs_lookup_path(&fs,"/victim",&id)==0);
+    CHECK(fs_set_writeback(&fs,1)==0);
+    CHECK(fs_write_file(&fs,id,0,(const unsigned char *)"after",5,20,&count)==0);
+    CHECK(fs_set_writeback(&fs,0)==0);
+    CHECK(fs_create_file(&fs,1,"resumed",7,0644,1,1,21,&created)==0 && created==expected);
+    CHECK(fs_mount(fd,&disk)==0);
+    contents(&disk,id,"after");
+    CHECK(close(fd)==0);
+}
+int main(int argc,char **argv)
+{
+    if (argc==3 && strcmp(argv[1],"--resume")==0) {
+        resume_pruned(argv[2]);
+        puts("PASS: mutation after pruning and ID watermarks.");
+        return 0;
+    }
+    CHECK(argc==5);
+    cache_and_links(argv[1]);
+    namespace_and_symlinks(argv[2]);
+    pressure(argv[3]);
+    retention_capacity(argv[4]);
+    puts("PASS: write-back visibility/durability, aliases, unlink handles, rename, rmdir, symlinks and remount.");
+    return 0;
+}
diff --git a/docs/FEATURES.md b/docs/FEATURES.md
new file mode 100644
--- /dev/null
+++ b/docs/FEATURES.md
@@ -0,0 +1,104 @@
+# Namespace, Write-back and Retention
+
+## Namespace transactions
+
+Unlink, rmdir, hard linking, symlink creation and rename use pending contexts.
+Affected inode records and directory changes share one transaction, followed
+by the index root and commit marker. Live tables are published only after
+successful commit synchronization.
+
+Directory-entry target zero is a deletion tombstone. Hard links share an
+inode; data, metadata and link counts are common to every alias. Directory
+hard links are rejected. Rename supports replacement, rejects type mismatch
+and nonempty directory replacement, and prevents directory cycles. The FUSE
+adapter supports ordinary rename and NOREPLACE, not EXCHANGE/WHITEOUT.
+
+The root cannot be removed. Rmdir requires an empty directory. Directory
+link counts are adjusted when subdirectories are removed or moved.
+
+## Symlinks
+
+Type-3 inodes store target text in normal data records. Readlink returns the
+text; path traversal resolves relative targets from the link's parent and
+absolute targets from the root. Traversal allows at most 40 link expansions.
+The path buffer is 4096 bytes including its terminating NUL.
+
+Final-component following is selectable: ordinary lookup follows links;
+FUSE getattr/readlink and link-source inspection can inspect the link itself.
+Intermediate links are followed. A trailing slash requires a directory.
+
+## Open files after unlink
+
+FUSE handles retain inode IDs. Removing the final name sets link count zero
+but retains the inode and data, allowing an already open handle to read/write.
+Orphan entries remain allocated until offline pruning. This is a conservative
+deferred-reclamation policy, not immediate close-time space reclamation.
+Offline maintenance locks exclude cooperative live mounts.
+
+## Filesystem write-back
+
+Writable FUSE mounts enable our user-space cache. Direct C callers opt in
+with fs_set_writeback(fs, 1); the default core mode remains synchronous.
+
+The cache holds at most eight dirty files and 1 MiB of buffered contents.
+Each cached file has a full byte buffer plus a coalesced dirty interval.
+Repeated writes merge in RAM. Reads and stat see the buffered contents, size
+and modification times. Flush commits the dirty interval through the normal
+out-of-place writer, preserving mappings outside the affected range.
+
+File versions advance when a dirty buffer is committed, not on each cached
+write. Historical views contain committed states only.
+
+Flush boundaries are explicit fs_sync, FUSE fsync, close/flush/release,
+O_SYNC/O_DSYNC writes, namespace/snapshot barriers, truncation, cache pressure
+and graceful unmount. There is no periodic background flush thread. The FUSE
+kernel writeback capability remains disabled; buffering belongs to our own
+filesystem implementation.
+
+Synchronization can report deferred storage errors. Successfully flushed
+files remain committed if another file's flush fails. Dirty data is retained
+in RAM on failure, but process termination or power loss can discard it.
+An ambiguous commit can require remounting before further modification.
+Disable caching with fs_set_writeback(fs, 0), which flushes before freeing it.
+Do not overwrite a live context with fs_mount while it owns dirty buffers.
+
+## Retention and pruning
+
+fs_maint gc preserves all committed history and removes abandoned records.
+fs_maint prune explicitly retains current state and all named snapshots,
+discarding historical versions not represented by those retained states.
+Versions lost under this policy return ENOENT through historical lookup.
+
+Pruning writes a separate image with full checkpoints. Each checkpoint has
+its own inode/data/directory state and persisted index. Inode IDs, retained
+versions and snapshot transaction targets are preserved; record IDs are fresh
+and identity watermarks prevent reuse of consumed IDs.
+
+The final checkpoint restores the current snapshot registry. Historical
+checkpoint views preserve filesystem namespace/content; their administrative
+snapshot registries are not recursively reconstructed.
+
+Linked inodes are retained; current orphans are omitted. A snapshot can still
+retain a file that has since been unlinked. Hard-link identities are preserved.
+The tool validates current state and every named snapshot before publication.
+
+Checkpoint copies can require substantial space. If the retained set cannot
+fit, pruning fails without changing the source or publishing a destination.
+Pruning is not guaranteed to reduce image occupancy for every snapshot set.
+No automatic online collection or configurable last-N-version policy exists.
+
+```bash
+./bin/fs_maint prune work/images/demo.img work/images/pruned.img
+```
+
+The source must be unmounted and the destination filename must be new.
+Review the validated destination before choosing it for subsequent mounts.
+
+## Compatibility and evaluation
+
+These are additive extensions to our private format-4 reader. Older binaries
+cannot interpret new record kinds and symlink/deletion semantics. Keep old
+images backed up and use the updated tools consistently.
+
+The updater runs deterministic regressions. Final evaluation still needs
+stress workloads, fault injection and live FUSE testing on Ubuntu/WSL.
"""

def normalized(data):
    return data.decode("utf-8").replace("\r\n", "\n").rstrip() + "\n"

def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()

def install(path, data, mode):
    path.parent.mkdir(parents=True, exist_ok=True)
    fd, name = tempfile.mkstemp(prefix=".upgrade-", dir=path.parent)
    try:
        with os.fdopen(fd, "wb") as stream:
            stream.write(data)
        os.chmod(name, mode)
        os.replace(name, path)
    finally:
        if os.path.exists(name):
            os.unlink(name)

def main():
    for program in ("git", "gcc"):
        if shutil.which(program) is None:
            raise RuntimeError("Required program missing: " + program)
    root = Path(subprocess.check_output(
        ["git", "rev-parse", "--show-toplevel"], text=True).strip())
    marker = root / "work/.namespace-writeback-installed.json"
    if marker.exists():
        previous = json.loads(marker.read_text())
        if all((root / p).is_file() and digest(root / p) == h
               for p, h in previous["files"].items()):
            print("Already installed; no files changed.")
            return
        raise RuntimeError("An earlier upgrade was modified. Do not reapply it.")
    head = subprocess.check_output(
        ["git", "rev-parse", "HEAD"], cwd=root, text=True).strip()
    if head != BASE:
        raise RuntimeError("Expected commit " + BASE + "; found " + head)
    paths = re.findall(r"^\+\+\+ b/(.+)$", PATCH, re.M)
    if len(paths) != len(set(paths)) or not paths:
        raise RuntimeError("Invalid embedded patch")
    for name in paths:
        path = Path(name)
        if path.is_absolute() or ".." in path.parts:
            raise RuntimeError("Invalid patch path")
        if path.suffix not in (".c", ".h"):
            continue
        original = subprocess.run(["git", "show", BASE + ":" + name],
            cwd=root, capture_output=True)
        current = root / name
        if original.returncode == 0:
            if not current.is_file() or normalized(current.read_bytes()) != normalized(original.stdout):
                raise RuntimeError("Uncommitted source changes: " + name)
        elif current.exists():
            raise RuntimeError("New-file collision: " + name)
    logs = ["Base: " + BASE, "Patch SHA256: " +
            hashlib.sha256(PATCH.encode()).hexdigest()]
    environment = dict(os.environ, LC_ALL="C")

    def run(args, cwd, expected=0):
        print("+ " + shlex.join(map(str, args)), flush=True)
        result = subprocess.run(list(map(str, args)), cwd=cwd,
            env=environment, text=True, stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT)
        logs.append("$ " + shlex.join(map(str, args)) + "\n" + result.stdout)
        if result.stdout:
            print(result.stdout, end="", flush=True)
        if expected is not None and result.returncode != expected:
            raise RuntimeError("Command failed with exit status " + str(result.returncode))
        return result

    with tempfile.TemporaryDirectory(prefix="ubifs-upgrade-") as directory:
        stage = Path(directory)
        for folder in ("src", "include", "tools", "tests", "docs"):
            for source in (root / folder).rglob("*"):
                if source.is_file() and source.suffix in (".c", ".h", ".md"):
                    destination = stage / source.relative_to(root)
                    destination.parent.mkdir(parents=True, exist_ok=True)
                    destination.write_text(normalized(source.read_bytes()))
        (stage / "README.md").write_text(normalized((root / "README.md").read_bytes()))
        patch_file = stage / "upgrade.patch"
        patch_file.write_text(PATCH)
        run(["git", "apply", "--check", "--ignore-space-change", patch_file], stage)
        run(["git", "apply", "--ignore-space-change", patch_file], stage)

        makefile = root / "Makefile"
        if makefile.is_file():
            text = normalized(makefile.read_bytes())
            if "src/fs_extensions.c" not in text and "src/*.c" not in text:
                if "src/fs_persist.c" not in text:
                    raise RuntimeError("Makefile source list needs manual inspection before this upgrade.")
                text = text.replace("src/fs_persist.c", "src/fs_persist.c src/fs_extensions.c")
            (stage / "Makefile").write_text(text)
            paths.append("Makefile")

        binary = stage / "bin"
        binary.mkdir()
        sources = sorted(str(p.relative_to(stage)) for p in (stage / "src").glob("*.c"))
        flags = ["-std=c11", "-D_FILE_OFFSET_BITS=64", "-Wall", "-Wextra",
                 "-Wpedantic", "-Werror", "-O1", "-g"]
        tools = ["mkfs_demo", "mkimage", "fs_admin", "fs_maint", "index_dump",
                 "flashctl", "erase", "readpage", "writepage"]
        tests = ["test_superblock", "test_page_header", "test_create",
                 "test_write", "test_ubi", "test_features"]
        for name in tools + tests:
            source = ("tests/" if name in tests else "tools/") + name + ".c"
            run(["gcc", *flags, source, *sources, "-o", binary / name], stage)

        fuse_built = False
        if shutil.which("pkg-config"):
            pkg = subprocess.run(["pkg-config", "--cflags", "--libs", "fuse3"],
                capture_output=True, text=True)
            if pkg.returncode == 0:
                run(["gcc", *flags, "tools/ubifs_mount.c", *sources,
                     *shlex.split(pkg.stdout), "-o", binary / "ubifs_mount"], stage)
                fuse_built = True
        if not fuse_built:
            print("FUSE build skipped: install pkg-config and libfuse3-dev before mounting.")

        images = stage / "images"
        images.mkdir()
        for name in ("test_superblock", "test_create"):
            image = images / (name + ".img")
            image.write_bytes(b"\xff" * 1048576)
            run([binary / name, image], stage)
        for name in ("test_page_header", "test_write"):
            run([binary / name], stage)
        for name in ("cache", "namespace", "pressure", "capacity", "hardware"):
            run([binary / "mkfs_demo", images / (name + ".img")], stage)
        run([binary / "test_features", *[images / (n + ".img")
             for n in ("cache", "namespace", "pressure", "capacity")]], stage)
        run([binary / "test_ubi", images / "hardware.img"], stage)

        for name in ("cache", "namespace"):
            source = images / (name + ".img")
            before = digest(source)
            run([binary / "fs_maint", "prune", source,
                 images / (name + "-pruned.img")], stage)
            if digest(source) != before:
                raise RuntimeError("Pruning changed its source")
        run([binary / "test_features", "--resume", images / "namespace-pruned.img"], stage)

        compact = images / "cache-pruned.img"
        before = digest(compact)
        for operation, source, destination in (
            ("backup", compact, images / "backup.img"),
            ("restore", images / "backup.img", images / "restored.img"),
            ("gc", compact, images / "gc.img"),
            ("prune", compact, images / "pruned-again.img")):
            run([binary / "fs_maint", operation, source, destination], stage)
        if digest(compact) != before or digest(images / "backup.img") != before or digest(images / "restored.img") != before:
            raise RuntimeError("Backup/source integrity mismatch")

        capacity = images / "capacity.img"
        before = digest(capacity)
        failed_output = images / "cannot-fit.img"
        result = run([binary / "fs_maint", "prune", capacity, failed_output], stage, None)
        if result.returncode == 0 or "No space left on device" not in result.stdout or failed_output.exists() or digest(capacity) != before:
            raise RuntimeError("Retention exhaustion did not fail safely")

        stamp = datetime.now(timezone.utc).strftime("%Y%m%dT%H%M%S%fZ")
        backup = root / "work/upgrade-backups" / stamp
        backup.mkdir(parents=True)
        (backup / "upgrade.patch").write_text(PATCH)
        (backup / "regression.log").write_text("\n".join(logs))
        originals = {}
        for name in paths:
            path = root / name
            originals[name] = (path.read_bytes(), path.stat().st_mode & 0o777) if path.exists() else None
            if originals[name] is not None:
                saved = backup / "originals" / name
                saved.parent.mkdir(parents=True, exist_ok=True)
                saved.write_bytes(originals[name][0])
        try:
            for name in paths:
                mode = originals[name][1] if originals[name] is not None else 0o644
                install(root / name, (stage / name).read_bytes(), mode)
            for executable in binary.iterdir():
                install(root / "bin" / executable.name, executable.read_bytes(), 0o755)
        except Exception:
            for name, original in originals.items():
                if original is None:
                    (root / name).unlink(missing_ok=True)
                else:
                    install(root / name, original[0], original[1])
            raise
        state = {"base": BASE, "backup": str(backup),
                 "files": {name: digest(root / name) for name in paths}}
        install(marker, (json.dumps(state, indent=2) + "\n").encode(), 0o600)
        print("Installed and regression-tested namespace, links, write-back and pruning.")
        print("Originals, readable patch and test log: " + str(backup))
        print("Existing filesystem images were not changed. No commit or push was made.")
        if not fuse_built:
            print("Rebuild ubifs_mount after installing the FUSE development dependency.")
        print("Live FUSE mounting and the final stress suite remain to be run.")

if __name__ == "__main__":
    try:
        main()
    except (RuntimeError, OSError, subprocess.SubprocessError) as exc:
        print("Upgrade stopped: " + str(exc), file=sys.stderr)
        sys.exit(1)