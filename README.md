# UBIFS-Inspired Flash Filesystem

A filesystem implemented in C11 over a simulated flash image, with a
FUSE 3 interface for normal Linux file operations.

## Team

- Kailash H — 2024A8PS0700G
- Sarath C — 2023AAPS0228G

**Course:** Data Storage Technologies and Networks — CS F446  
**Faculty:** Dr. Biju K Raveendran  
**Institution:** BITS Pilani, K. K. Birla Goa Campus

## Project objective

Our objective is to understand and implement selected filesystem
operations together with mechanisms motivated by flash storage and UBIFS.

UBIFS stands for UBI File System. UBI stands for Unsorted Block Images.

Our project uses a custom image format and simulates selected flash
constraints over a regular file.

Our implementation does not mount native Linux UBIFS images. We implement
an educational UBI-style logical-to-physical mapping layer and NAND
simulator using our own storage format.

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
- Persistent logical eraseblock (LEB) to physical eraseblock (PEB) mapping.
- Spare blocks, bad-block retirement and block relocation.
- Dynamic and static wear leveling with recorded erase counts.
- Simulated per-page OOB storage and Hamming SECDED ECC.
- Explicit bit-flip injection, scrubbing and hardware-state inspection.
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

These additional features belong to our project. They should not be
interpreted as claims about native UBIFS interfaces.

### Namespace and write-back additions

- Atomic unlink, rmdir and rename, including destination replacement.
- Hard links sharing inode identity, contents and link counts.
- Symbolic links, readlink, relative targets and bounded link traversal.
- Continued access through an open file handle after unlink.
- Optional bounded filesystem data write-back, enabled for writable FUSE mounts.
- Offline pruning retaining current state and every named snapshot.

## Requirements

- Ubuntu/Linux
- A C11 compiler
- pkg-config
- FUSE 3 development files
- An accessible `/dev/fuse` for live mounting
- Python 3 for the planned automated integration and stress tests

On Ubuntu:

```bash
sudo apt update
sudo apt install build-essential pkg-config fuse3 libfuse3-dev python3
```

## Build

From the repository root:

```bash
mkdir -p bin

for tool in mkfs_demo fs_admin fs_maint index_dump flashctl; do
    gcc -std=c11 -Wall -Wextra -Wpedantic -Werror -O1 -g \
        "tools/$tool.c" src/*.c -o "bin/$tool" || exit 1
done

gcc -std=c11 -Wall -Wextra -Wpedantic -Werror -O1 -g \
    tools/ubifs_mount.c src/*.c \
    $(pkg-config --cflags --libs fuse3) -o bin/ubifs_mount
```

All implementation modules, including `src/ubi.c`, must be linked.

The wildcard is appropriate because `src/` contains library modules.
Standalone programs belong under `tools/` or `tests/`.

Build outputs go under `bin/`.

Test procedures are documented in [TEST_PLAN.md](docs/TEST_PLAN.md).

## Create and mount an image

```bash
mkdir -p work/images mnt
./bin/mkfs_demo work/images/demo.img
./bin/ubifs_mount work/images/demo.img mnt
```

The formatter refuses to overwrite an existing image.

New images use the NAND/UBI simulation described below. Existing 1 MiB
flat images remain supported through the legacy storage path.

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

The collector relocates committed records and updates their stored
logical page-slot references.

UBI mapping independently translates logical slots to physical NAND
pages.

Collection reclaims abandoned or torn records while preserving all
committed versions and snapshots.

Zero reclaimed pages is expected when all occupied pages belong to
retained history.

## Geometry and capacities

| Item | Value |
|---|---:|
| Logical volume size | 1,048,576 bytes |
| New NAND image size, including OOB | 1,453,056 bytes |
| Legacy flat image size | 1,048,576 bytes |
| Logical page data area | 4,096 bytes |
| Simulated OOB per physical page | 32 bytes |
| Physical page including OOB | 4,128 bytes |
| Common record header | 64 bytes |
| Maximum data payload | 4,032 bytes |
| Pages per eraseblock | 16 |
| Logical eraseblock size | 65,536 bytes |
| Physical eraseblock including OOB | 66,048 bytes |
| Logical eraseblocks | 16 |
| Physical eraseblocks | 22 |
| UBI mapping-metadata blocks | 2 |
| Initial spare physical blocks | 4 |
| Reserved logical blocks | First and last |
| Usable record pages | 224 |
| Inode capacity | 32, including root |
| Directory-entry capacity | 64 |
| Cumulative RAM data mappings | 256 |
| Named snapshots | 16 |
| Snapshot-name limit | 63 bytes |
| File-name limit | 255 bytes |

The 64-byte filesystem header is inside the 4,096-byte page data area.
The NAND OOB bytes are separate simulator/controller metadata.

Header and payload do not occupy separate filesystem pages.

Metadata, index nodes, commit records and retained history consume usable
logical pages. Physical image size is not usable file-data capacity.

A resource limit can be reached before the physical image is full.

## Prune obsolete history

With the source unmounted:

```bash
./bin/fs_maint prune work/images/demo.img work/images/pruned.img
```

This explicitly retains current state and all named snapshots, discarding
other historical versions. It preserves inode IDs and checks retained views.
The source is unchanged and an existing destination is never overwritten.
Retained checkpoints must fit in the volume; otherwise pruning fails safely.

## Hardware inspection and tests

Unmount the image before using the hardware tool:

```bash
./bin/flashctl work/images/demo.img info
./bin/flashctl work/images/demo.img scrub 1
```

`info` reports:

- LEB-to-PEB mapping
- Bad blocks
- Spare blocks
- Erase counts
- Mapping generation

`scrub` relocates a logical block and regenerates ECC for readable pages.

The tool also supports explicit bad-block retirement, bit-flip injection
and destructive block erasure.

Run fault-injection tests only on disposable images. The hardware test
deliberately exhausts its image's spare blocks.

See [UBI_HARDWARE.md](docs/UBI_HARDWARE.md) for layout, commands, recovery
behavior and simulator limitations.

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

- This is a POSIX subset using our custom format, not native Linux UBIFS/UBI.
- Special files, xattrs, chmod and chown are not implemented.
- Compression is intentionally omitted.
- Access time is not persisted on every read; ctime is metadata-change time.
- FUSE uses one request thread and kernel permission checking.
- Namespace operations and truncation commit synchronously.
- Buffered data requires sync; close, namespace barriers, cache pressure and
  graceful unmount also flush it. There is no periodic background flush thread.
- The cache holds at most eight dirty files and 1 MiB of buffered file data.
- Errors can be deferred to synchronization. Power loss can discard dirty RAM.
- Transactions are atomic per operation/file flush, not across all dirty files.
- Unlinked inode entries remain allocated until offline pruning.
- RAM tables and the small volume impose fixed capacity limits.
- The index covers file data; metadata/history recovery still scans the journal.
- Tree planning can rewrite additional nodes when grouping changes.
- GC and pruning are offline operations creating a separate image.
- UBI/NAND behavior is simulated; mapping PEBs 0 and 1 are fixed and not retired.
- ECC is SECDED per 512 bytes; exhaustive physical crash safety is not claimed.
- Extended format-4 records require the updated reader. Older binaries cannot
  interpret symlinks, deletion records or pruning checkpoints.

## Interactive filesystem observatory

We provide two interfaces to the same C test engine:

- `tests/fs_runner.c`: standalone tests with human-readable and JSONL output.
- `tools/fs_console.py`: a local browser dashboard that launches the C runner
  and displays its actual results.

The dashboard provides:

- Complete-suite and individual-case execution.
- Configurable random seed and model-operation count.
- Live execution events, assertion counts, timings and failure diagnostics.
- Logical-to-physical block mappings, bad-block state and erase distributions.
- Persisted file-data index diagrams read using `index_dump`.
- Per-case operation traces.
- Downloadable JSON reports.
- A separate disposable FUSE playground with a browser command terminal.

### Build the test runner

First build the normal tools using the repository's Build instructions.

Then build the runner:

```bash
mkdir -p bin

gcc -std=c11 -Wall -Wextra -Wpedantic -Werror -O1 -g \
    -DTEST_COMMIT="\"$(git rev-parse --short=12 HEAD 2>/dev/null || printf 'source-zip')\"" \
    tests/fs_runner.c src/*.c \
    -Wl,--wrap=pread,--wrap=pwrite,--wrap=fsync \
    -o bin/fs_runner
```

The linker wrapping flags are required for the runner's I/O accounting
and fault-injection tests.

### Launch the dashboard

Run inside Ubuntu/Linux or Ubuntu under WSL with Python 3.9 or newer:

```bash
python3 tools/fs_console.py
```

Open http://localhost:8765.

No third-party Python packages, CDN assets or internet connection are required.

Optional arguments:

```bash
python3 tools/fs_console.py --port 8766 --no-browser
```

The dashboard requires `bin/fs_runner` and `bin/fs_maint`.
Tree inspection additionally requires `bin/index_dump`.

### FUSE playground

Click **Create & mount** to format and mount a new playground image.

This requires:

- An accessible `/dev/fuse`.
- `bin/mkfs_demo`.
- `bin/ubifs_mount`.
- `fusermount3`.

Example terminal command:

```bash
mkdir demo; printf 'Hello\n' > demo/notes.txt; cat demo/notes.txt
```

The terminal executes local Bash commands with the privileges of the
Linux user running the application. It is not a sandbox.

Each submitted command starts at the playground mount root.
Use `cd directory && command` for operations within a subdirectory.

Commands have a 20-second execution limit and bounded output.
Interactive programs requiring a TTY are not supported.

Use **Unmount** before finishing. Stop the server with Ctrl+C.

### Reports and retained artifacts

Session logs and playground images are retained under:

```text
work/console-*/
```

The C runner retains test images and traces under:

```text
work/fs-tests-*/
```

The dashboard's **Export report** button saves the current run's
configuration, provenance, case results, metrics and summary as JSON.

Hardware and filesystem inspector values describe each completed case's
reported final state. Tree diagrams come from that case's persisted image.

I/O counters cover the runner's worker process; external maintenance
subprocesses are excluded.

### Test scope

The automated suite exercises the C filesystem core and simulated
flash/UBI hardware.

A passing suite does not certify live mounted-FUSE behavior or physical
power-cut tolerance. The separate FUSE playground supports manual testing
through normal Linux commands.

The web server binds only to `127.0.0.1`.

## Remaining implementation milestones

The previously planned namespace, linking, write-back and retention features
are implemented.

See [FEATURES.md](docs/FEATURES.md) for the exact semantics and limitations.

## Evaluation

See:

- [Design](docs/DESIGN.md)
- [UBI and hardware simulation](docs/UBI_HARDWARE.md)
- [Test plan](docs/TEST_PLAN.md)
- [Results](docs/RESULTS.md)
- [Contributions](docs/CONTRIBUTIONS.md)
- [Evidence](docs/evidence/README.md)

Development checks and final stress-suite results are reported
separately. Test results identify the tested source revision.

## References

- Linux UBIFS documentation:
  https://docs.kernel.org/filesystems/ubifs.html
- FUSE API documentation:
  https://libfuse.github.io/doxygen/structfuse__operations.html
