# Namespace, Write-back and Retention

## Namespace transactions

Unlink, rmdir, hard linking, symlink creation and rename use pending contexts.
Affected inode records and directory changes share one transaction, followed
by the index root and commit marker. Live tables are published only after
successful commit synchronization.

Directory-entry target zero is a deletion tombstone. Hard links share an
inode; data, metadata and link counts are common to every alias. Directory
hard links are rejected. Rename supports replacement, rejects type mismatch
and nonempty directory replacement, and prevents directory cycles. The FUSE
adapter supports ordinary rename and NOREPLACE, not EXCHANGE/WHITEOUT.

The root cannot be removed. Rmdir requires an empty directory. Directory
link counts are adjusted when subdirectories are removed or moved.

## Symlinks

Type-3 inodes store target text in normal data records. Readlink returns the
text; path traversal resolves relative targets from the link's parent and
absolute targets from the root. Traversal allows at most 40 link expansions.
The path buffer is 4096 bytes including its terminating NUL.

Final-component following is selectable: ordinary lookup follows links;
FUSE getattr/readlink and link-source inspection can inspect the link itself.
Intermediate links are followed. A trailing slash requires a directory.

## Open files after unlink

FUSE handles retain inode IDs. Removing the final name sets link count zero
but retains the inode and data, allowing an already open handle to read/write.
Orphan entries remain allocated until offline pruning. This is a conservative
deferred-reclamation policy, not immediate close-time space reclamation.
Offline maintenance locks exclude cooperative live mounts.

## Filesystem write-back

Writable FUSE mounts enable our user-space cache. Direct C callers opt in
with fs_set_writeback(fs, 1); the default core mode remains synchronous.

The cache holds at most eight dirty files and 1 MiB of buffered contents.
Each cached file has a full byte buffer plus a coalesced dirty interval.
Repeated writes merge in RAM. Reads and stat see the buffered contents, size
and modification times. Flush commits the dirty interval through the normal
out-of-place writer, preserving mappings outside the affected range.

File versions advance when a dirty buffer is committed, not on each cached
write. Historical views contain committed states only.

Flush boundaries are explicit fs_sync, FUSE fsync, close/flush/release,
O_SYNC/O_DSYNC writes, namespace/snapshot barriers, truncation, cache pressure
and graceful unmount. There is no periodic background flush thread. The FUSE
kernel writeback capability remains disabled; buffering belongs to our own
filesystem implementation.

Synchronization can report deferred storage errors. Successfully flushed
files remain committed if another file's flush fails. Dirty data is retained
in RAM on failure, but process termination or power loss can discard it.
An ambiguous commit can require remounting before further modification.
Disable caching with fs_set_writeback(fs, 0), which flushes before freeing it.
Do not overwrite a live context with fs_mount while it owns dirty buffers.

## Retention and pruning

fs_maint gc preserves all committed history and removes abandoned records.
fs_maint prune explicitly retains current state and all named snapshots,
discarding historical versions not represented by those retained states.
Versions lost under this policy return ENOENT through historical lookup.

Pruning writes a separate image with full checkpoints. Each checkpoint has
its own inode/data/directory state and persisted index. Inode IDs, retained
versions and snapshot transaction targets are preserved; record IDs are fresh
and identity watermarks prevent reuse of consumed IDs.

The final checkpoint restores the current snapshot registry. Historical
checkpoint views preserve filesystem namespace/content; their administrative
snapshot registries are not recursively reconstructed.

Linked inodes are retained; current orphans are omitted. A snapshot can still
retain a file that has since been unlinked. Hard-link identities are preserved.
The tool validates current state and every named snapshot before publication.

Checkpoint copies can require substantial space. If the retained set cannot
fit, pruning fails without changing the source or publishing a destination.
Pruning is not guaranteed to reduce image occupancy for every snapshot set.
No automatic online collection or configurable last-N-version policy exists.

```bash
./bin/fs_maint prune work/images/demo.img work/images/pruned.img
```

The source must be unmounted and the destination filename must be new.
Review the validated destination before choosing it for subsequent mounts.

## Compatibility and evaluation

These are additive extensions to our private format-4 reader. Older binaries
cannot interpret new record kinds and symlink/deletion semantics. Keep old
images backed up and use the updated tools consistently.

The updater runs deterministic regressions. Final evaluation still needs
stress workloads, fault injection and live FUSE testing on Ubuntu/WSL.
