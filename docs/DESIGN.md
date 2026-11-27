# Filesystem Design

## 1. Architecture

Our filesystem is organized into the following modules.

| Module | Responsibility |
|---|---|
| `flash.c` | Page reads, erased-page programming and eraseblock erasure |
| `fs_alloc.c` | RAM allocation state for usable pages |
| `fs_format.c` | Serialization, field validation, CRC32 and ID watermarks |
| `fs_store.c` | Typed record storage, loading and append allocation |
| `fs_core.c` | Namespace operations, metadata, reads and operation preparation |
| `fs_persist.c` | Commit publication, recovery, versions and snapshots |
| `fs_index.c` | Persisted data-index construction, lookup and inspection |

FUSE and administrative tools invoke these modules. The FUSE adapter
translates paths and Linux requests into our filesystem operations.

The backing image descriptor belongs to the caller. Core operations do
not close it.

## 2. Flash simulation

The image contains 256 pages organized into 16 eraseblocks.

A page is 4,096 bytes. An eraseblock contains 16 pages.

Programming is restricted to erased pages. Erasure restores an entire
block to 0xFF.

This is a conservative flash model implemented over a regular host file.
It does not reproduce NAND electrical behavior, ECC, bad blocks or wear.

Block 0 contains control information. Block 15 is reserved. Ordinary
records occupy pages 16 through 239.

## 3. Record representation

Each record occupies one physical page:

- 64-byte common header
- Declared payload
- Unused space padded with 0xFF

File data can therefore occupy at most 4,032 bytes per record.

All multi-byte integers are encoded explicitly in little-endian order.
Host C structure layout is not written directly to the image.

### Common header

| Offset | Bytes | Field |
|---:|---:|---|
| 0 | 4 | Magic |
| 4 | 2 | Format version |
| 6 | 2 | Record kind |
| 8 | 8 | Record ID |
| 16 | 8 | Containing physical page slot |
| 24 | 8 | File/object ID |
| 32 | 8 | File/object version |
| 40 | 8 | Transaction ID |
| 48 | 4 | Logical file-page index |
| 52 | 4 | Payload length |
| 56 | 4 | Payload CRC32 |
| 60 | 4 | Header CRC32 |

The header CRC covers the first 60 bytes. The payload CRC covers exactly
the declared payload length.

CRC32 uses reflected polynomial 0xEDB88320, initial value 0xFFFFFFFF and
final XOR 0xFFFFFFFF.

CRC detects corruption; it does not repair it or provide authentication.

### Payload types

| Type | Encoded size | Contents |
|---|---:|---|
| Inode | 64 bytes | Identity, version, size, timestamps, type, permissions, ownership and link count |
| Directory entry | 276 bytes | Parent ID, target ID, name length and name buffer |
| File data | Up to 4,032 bytes | File contents |
| Commit | 16 bytes | First member-record ID and member-record count |
| Index node | 144 bytes | Level, count, reserved bytes and four index entries |
| Index root | 24 bytes | Root slot, record ID, level and reserved bytes |
| Snapshot | 88 bytes | Target transaction, timestamp, name length, reserved bytes and name |

## 4. Superblock and watermark

The 24-byte base superblock contains six 32-bit fields:

1. Magic
2. Format version
3. Page size
4. Pages per block
5. Block count
6. Image size

An optional 32-byte ID watermark follows the base superblock. It contains
a magic value, next file ID, next record ID, next transaction ID and CRC.

Images without a watermark have erased bytes in this region.

Compaction writes the watermark to preserve IDs consumed by abandoned
records that are removed from the compacted image.

## 5. RAM context

The context stores:

- Image descriptor
- Read-only and recovery-required flags
- Last committed transaction
- Current index-root reference
- Page allocation states
- Current inode and directory tables
- Versioned data mappings
- Snapshot registry
- Identity counters

Allocation states distinguish unavailable, free, reserved and used pages.

RAM tables have fixed capacities. Capacity checks are part of the
operation-validation path.

## 6. Namespace and metadata

Directory entries map a parent directory and a name to a target inode.

The root inode has ID 1.

Path lookup walks absolute path components. Repeated separators are
accepted. `.` retains the current directory, and `..` resolves its parent.
The root's parent is treated as the root.

Directories are not hard-linked; each non-root directory has one parent.

Metadata includes ownership, permissions, size, type, link count and
timestamps. `ctime` records metadata change time.

FUSE delegates permission checks to the kernel using default_permissions.
The underlying core API does not implement a separate credential-based
authorization layer.

## 7. File-data updates

A write prepares a new inode version.

Changed data pages are appended to new locations. Unchanged pages can
retain their existing stored records.

The new version receives a complete mapping set. Reused records retain
their original stored versions, while the new mappings belong to the
new inode version.

File growth fills gaps with zeros. Truncation adjusts the visible size
and retained mappings. Earlier committed records remain available for
history.

## 8. Persisted index

Keys are ordered pairs:

(file ID, logical file-page index)

A leaf entry maps a key to a data-record slot and record ID.

An internal entry identifies a child and stores its maximum key.

Each node contains at most four entries. Level 0 denotes a leaf.

Search starts at the persisted root and follows the first child whose
maximum key includes the requested key.

For update planning, we assemble a candidate tree from current RAM
mappings and compare it against stored nodes. Identical nodes retain
their locations. Changed nodes are appended.

For a single-key overwrite with unchanged grouping, the changed leaf
and its ancestors acquire new locations. Other branches are reused.

Insertions and removals can change grouping and rewrite additional nodes.
This is a simplified update planner rather than a full incremental
B+ tree insertion/deletion implementation.

## 9. Transaction publication

Modifying operations follow this order:

1. Validate arguments and available resources.
2. Copy the current context into a pending context.
3. Consume identities before attempting record writes.
4. Append data and metadata records.
5. Prepare and append changed index nodes.
6. Append the index-root record.
7. Synchronize preceding records.
8. Append the commit record.
9. Synchronize the commit.
10. Publish the pending context.

The commit identifies a contiguous range of member-record IDs.

A failed operation does not publish its pending namespace and mappings.
Attempted pages and consumed identities are retained as necessary.

A failure after storage attempts begin can mark the context as requiring
recovery, preventing further modifications until remounting.

If the final synchronization fails, the commit may or may not have reached
durable storage. Recovery determines the state subsequently visible.

## 10. Recovery and journaling

The append-only records and commit markers form our journal mechanism.

Mounting validates the image, scans usable pages, identifies commits and
replays complete transactions in order.

Each committed transaction must contain all referenced members with valid
checksums. Recovery reconstructs metadata and mappings and validates the
transaction's index root.

Records without a valid commit are excluded from the recovered namespace.
Their pages remain occupied until collection.

An invalid commit can be treated as incomplete. Corruption of members
required by a valid commit causes recovery to fail. Destruction of required
earlier history can also prevent mounting.

The current data-root records are persisted checkpoints for the data
index. They do not eliminate metadata journal scanning.

## 11. Versions and snapshots

Opening a file version replays through the transaction that first
established that inode version.

A named snapshot records the previously committed filesystem state.
Opening the snapshot replays through its target transaction.

Historical contexts are marked read-only. The FUSE adapter also mounts
snapshot views with the read-only option.

Snapshots preserve namespace and file contents at the selected committed
state. Their creation records are themselves transactionally committed.

## 12. Backup and offline collection

Backup and restore copy the complete image, synchronize it, compare it
byte-for-byte and validate the resulting filesystem.

Collection retains every committed member and commit record. It discards
uncommitted or torn records and assigns compacted locations.

Containing-page slots, index entries and root pointers are translated.
Affected CRCs are regenerated. Record IDs and transaction IDs are retained.

The destination is constructed separately, synchronized and validated.
It is published without overwriting an existing destination, followed by
parent-directory synchronization.

The source remains unchanged.

All committed history remains live under the current retention policy.
Collection therefore does not reclaim old committed versions.

## 13. Atomicity and concurrency

Atomic publication applies to one committed filesystem operation.

A shell command or application request can invoke multiple operations or
FUSE write callbacks. Truncation followed by writing is not one combined
transaction.

FUSE runs with one request thread. Image locks prevent conflicting
cooperative mount and maintenance processes.

Administrative commands are normally run while the live image is
unmounted.

## 14. Differences from native UBIFS

Our implementation uses a regular image file and a custom format.

It does not implement UBI, MTD access, wear leveling, bad-block management,
ECC, compression or native UBIFS compatibility.

It commits modifications synchronously and reconstructs metadata by
journal scanning.

These choices keep the implementation inspectable within the project
scope while demonstrating flash-oriented storage mechanisms.