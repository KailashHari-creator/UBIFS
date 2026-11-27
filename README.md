# UBIFS-Inspired Flash Filesystem

A filesystem implemented in C11 over a simulated flash image, with a
FUSE 3 interface for normal Linux file operations.

**Team members**

- Kailash H — [2024A8PS0700G]
- Sarath C — [Sarath fill ur ID here]

**Course:** Data Storage Technologies and Networks [CS F446]  
**Faculty:** Dr. Biju K Raveendran 
**Institution:** BITS Pilani, K. K. Birla Goa Campus

## Project objective

Our objective is to understand and implement selected filesystem
operations together with mechanisms motivated by flash storage and UBIFS.

UBIFS stands for UBI File System. UBI stands for Unsorted Block Images.
Our project uses a custom image format and simulates selected flash
constraints over a regular file.

Our implementation does not mount native Linux UBIFS images and does
not implement the Linux UBI layer.

## Implemented functionality

### Standard filesystem operations

- Create regular files and directories.
- Resolve absolute paths and nested directory names.
- Handle repeated path separators, `.` and `..`.
- Read and write at arbitrary byte offsets.
- Append to files.
- Truncate files and extend them with zero-filled gaps.
- Enumerate directory entries.
- Retrieve file metadata.
- Access the filesystem through FUSE.

### Flash-oriented mechanisms

- Fixed-size pages and eraseblocks.
- Programming restricted to erased pages.
- Whole-block erasure.
- Out-of-place record updates.
- Explicit little-endian serialization.
- Header and payload CRC32 validation.
- Append-only transactional records.
- Durable commit records and recovery replay.
- A persisted B+ style file-data index.
- Reuse of unchanged index nodes.
- New flash locations for changed index nodes and roots.

### Additional project functionality

- Read-only access to earlier file versions.
- Persistent named filesystem snapshots.
- Read-only snapshot mounting through FUSE.
- Verified image backup and restore.
- Offline compaction preserving committed history.
- Persistent ID watermarks after compaction.

These additional features are features of our project; they should not
be interpreted as claims about native UBIFS interfaces.

## Requirements

- Ubuntu/Linux
- A C11 compiler
- GNU Make
- pkg-config
- FUSE 3 development files
- An accessible `/dev/fuse` for live mounting
- Python 3 for the planned automated integration/stress tests

On Ubuntu:

```bash
sudo apt update
sudo apt install build-essential pkg-config fuse3 libfuse3-dev python3
```

## Build

From the repository root:

```bash
make
```

Useful targets:

```bash
make tools
make fuse
make test
make sanitize
make clean
```

Executables are generated in `bin/`, with intermediate files in
`build/`.

`make clean` removes build products. It does not remove filesystem
images stored under `work/`.

## Create and mount an image

```bash
mkdir -p work/images mnt
./bin/mkfs_demo work/images/demo.img
./bin/ubifs_mount work/images/demo.img mnt
```

The formatter refuses to overwrite an existing image.

The mount runs in the foreground. Use a second terminal for filesystem
operations:

```bash
mkdir mnt/work
printf 'Hello\n' > mnt/work/notes.txt
printf 'Another line\n' >> mnt/work/notes.txt
cat mnt/work/notes.txt
ls -l mnt/work
stat mnt/work/notes.txt
```

Unmount from the second terminal:

```bash
fusermount3 -u mnt
```

Mount the same image again to inspect its persisted contents:

```bash
./bin/ubifs_mount work/images/demo.img mnt
```

Do not reformat an image when the intention is to reopen it.

## History and snapshots

Run administrative commands while the image is unmounted.

List file versions:

```bash
./bin/fs_admin work/images/demo.img history /work/notes.txt
```

Read a particular version:

```bash
./bin/fs_admin work/images/demo.img cat-version /work/notes.txt 2
```

Create and list snapshots:

```bash
./bin/fs_admin work/images/demo.img snapshot baseline
./bin/fs_admin work/images/demo.img snapshots
```

Mount a snapshot read-only:

```bash
./bin/ubifs_mount work/images/demo.img mnt baseline
```

Omit the snapshot name to mount the current filesystem state.

A shell command can generate multiple modifying operations. For example,
overwriting through `>` can truncate and then write, producing separate
file versions.

## Backup, restore and collection

Use new destination filenames:

```bash
./bin/fs_maint backup work/images/demo.img work/images/backup.img
./bin/fs_maint restore work/images/backup.img work/images/restored.img
./bin/fs_maint gc work/images/demo.img work/images/compacted.img
```

The source image remains unchanged.

Backup and restore perform complete-image comparison. All three
operations validate the resulting filesystem before publishing the
destination.

The collector relocates committed records and updates stored physical
references. It reclaims abandoned or torn records while preserving all
committed versions and snapshots.

Zero reclaimed pages is expected when all occupied pages belong to
retained history.

## Geometry and capacities

| Item | Value |
|---|---:|
| Raw image size | 1,048,576 bytes |
| Page size | 4,096 bytes |
| Common record header | 64 bytes |
| Maximum data payload | 4,032 bytes |
| Pages per eraseblock | 16 |
| Eraseblock size | 65,536 bytes |
| Eraseblocks | 16 |
| Reserved blocks | First and last |
| Usable record pages | 224 |
| Inode capacity | 32, including root |
| Directory-entry capacity | 64 |
| Cumulative RAM data mappings | 256 |
| Named snapshots | 16 |
| Snapshot-name limit | 63 bytes |
| File-name limit | 255 bytes |

Metadata, index nodes, commit records and retained history consume usable
pages. The raw image size is not the usable file-data capacity.

A resource limit can be reached before the physical image is full.

## Repository organization

| Directory | Purpose |
|---|---|
| `src/` | Filesystem implementation |
| `include/` | Headers and format definitions |
| `tools/` | Mount, formatting, administration and maintenance programs |
| `tests/` | Test sources and runners |
| `docs/` | Design, test plan, results and contributions |
| `docs/evidence/` | Selected evaluation evidence |
| `bin/` | Generated executables |
| `build/` | Generated compilation files |
| `work/` | Local images, backups and exported contents |
| `artifacts/` | Generated test logs |
| `mnt/` | Mountpoint |

Generated files and runtime images are excluded from normal Git tracking.

## Scope and limitations

- The implementation provides a POSIX subset.
- Deletion, rename, hard links, symbolic links, special files, xattrs,
  chmod and chown are not implemented.
- Access time is stored but is not currently persisted on every read.
- `ctime` is metadata-change time, not creation time.
- FUSE runs with one request thread and kernel permission checking.
- Modifying operations commit synchronously.
- Write-back caching is not implemented.
- The persisted index covers file-data mappings.
- Metadata and history recovery still scan and replay the journal.
- Tree planning scans RAM mappings and reuses identical stored nodes.
- Insertions can rewrite more nodes than an incremental tree algorithm.
- History is retained without automatic pruning.
- Collection is offline compaction, not background in-place flash GC.
- There is no UBI mapping layer, wear leveling, ECC or bad-block handling.
- Compression was intentionally omitted.

## Evaluation

See:

- `docs/DESIGN.md`
- `docs/TEST_PLAN.md`
- `docs/RESULTS.md`
- `docs/CONTRIBUTIONS.md`
- `docs/evidence/README.md`

The baseline tests and the comprehensive stress suite are reported
separately. Test results identify the exact tested source revision.

## References

- Linux UBIFS documentation:
  https://docs.kernel.org/filesystems/ubifs.html
- FUSE API documentation:
  https://libfuse.github.io/doxygen/structfuse__operations.html