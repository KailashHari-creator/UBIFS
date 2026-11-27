# UBI and NAND Simulation

## Purpose and boundaries

The filesystem uses logical page slots.

Our UBI-style layer maps logical eraseblocks to physical eraseblocks in a
regular host file.

A lower set of private routines in the same module simulates NAND pages,
OOB, erased-page programming and ECC.

This is our educational implementation, not the native Linux UBI format,
a real MTD driver or a NAND electrical model.

## Geometry

| Item | Value |
|---|---:|
| Filesystem format version | 4 |
| Simulator mapping format version | 1 |
| Logical volume | 1,048,576 bytes |
| Logical eraseblocks | 16 |
| Data bytes per page | 4,096 |
| Pages per eraseblock | 16 |
| OOB bytes per physical page | 32 |
| Raw physical page | 4,128 bytes |
| Raw physical eraseblock | 66,048 bytes |
| Total physical eraseblocks | 22 |
| Mapping metadata PEBs | 0 and 1 |
| Initially mapped PEBs | 2 through 17 |
| Initial spare PEBs | 18 through 21 |
| Complete raw image | 1,453,056 bytes |

The common filesystem header occupies 64 bytes inside the 4,096-byte
data area.

A data record therefore carries at most 4,032 payload bytes.

OOB is separate hardware/controller metadata. It does not enlarge the
filesystem payload.

For logical page slot `s`:

```text
LEB = s / 16
page_within_block = s % 16
PEB = mapping[LEB]
raw_page_offset = (PEB * 16 + page_within_block) * 4128
```

Physical pages store data first and OOB immediately afterward.

## Mapping metadata

Each mapping record contains:

- Magic
- Simulator version
- Generation
- Geometry
- Bad-block mask
- LEB-to-PEB table
- Erase counts
- CRC32

A mapping record occupies a page in one of two metadata banks and also
has NAND ECC.

Attach reads both banks and selects the newest valid generation.

The current bank is appended until full. Publication then erases and
uses the other bank.

The previous bank remains available during this rollover.

Physical bad markers are also checked during attach. An active mapping
pointing to a physically marked bad block is rejected.

## Relocation and retirement

Relocation follows this order:

1. Select a spare destination.
2. Erase the destination and prepare its pages.
3. Synchronize replacement contents.
4. Append and synchronize a new mapping generation.
5. Publish the new in-memory mapping.
6. For retirement, mark the old physical block bad.

The old block is not erased while it remains the active mapping.

An interrupted preparation can leave an unused partial spare, which must
be erased before reuse.

Explicit retirement of a mapped block relocates it first.

Retiring a spare reduces available reserve capacity.

Without a replacement spare, relocation and erase-by-remapping fail with
ENOSPC rather than destroying the active mapping.

A program failure can trigger replacement of the affected LEB, retrying
the requested page in the destination.

Busy-page and descriptor/access errors are returned directly.

The implementation does not emulate every NAND controller or
erase-failure recovery path.

## Programming and ECC

A raw page must be erased, including its OOB, before programming.

Even programming all-0xFF data consumes a page because its OOB records
the operation.

Erasure resets a complete physical block.

OOB includes:

| OOB offset | Contents |
|---:|---|
| 0 through 3 | ECC-format magic |
| 4 | Programmed-page indicator |
| 8 through 23 | Eight 16-bit SECDED values |
| 31 | Bad-block marker on the first page of a PEB |

Each 512-byte data chunk has Hamming SECDED protection.

Reads correct a single data-bit error in RAM or account for a
correctable ECC-bit error.

Two errors within a protected codeword are detected. More extensive
errors are outside that guarantee.

Filesystem CRCs provide a separate integrity check after ECC processing.

Normal reads do not rewrite corrected pages.

Explicit scrub relocates the LEB and regenerates ECC for readable pages.

Uncorrectable raw pages are preserved during relocation rather than
silently repaired or discarded.

Scrub success does not mean previously uncorrectable data has been
repaired.

During filesystem recovery, unreadable pages are occupied, not reusable.

An unreadable uncommitted page may be skipped. A missing or invalid
member required by a valid commit causes recovery to fail.

## Wear policy

Dynamic allocation chooses a spare with a low recorded erase count.

Static leveling considers moving a cold mapped block into a more worn
spare when their count difference reaches four.

This releases the lower-wear physical block for subsequent use.

Data-pool spare candidates reaching the artificial 10,000-erase limit
are retired.

Metadata-bank erase counts are tracked, but the two metadata PEBs are
fixed and do not implement retirement.

Erase counts are persisted with mapping state.

Exact accounting of every erase across interrupted preparation or
metadata publication is not guaranteed.

The limit is an educational policy, not a measured hardware endurance
rating.

## Inspection and fault injection

All hardware commands require an unmounted image and use cooperative
locks.

```bash
./bin/flashctl work/images/nand-demo.img info
./bin/flashctl work/images/nand-demo.img scrub 1
```

Additional command forms:

```text
flashctl IMAGE bad PHYSICAL_BLOCK
flashctl IMAGE erase LOGICAL_BLOCK
flashctl IMAGE flip PHYSICAL_BLOCK PAGE_WITHIN_BLOCK BYTE_WITHIN_DATA BIT
```

Read the current mapping before choosing a physical block. It can change
after erasure, scrubbing, retirement or wear leveling.

Block erasure and bit-flip injection are destructive test operations.
Use disposable images.

Byte offsets for `flip` are 0 through 4095. Bits are 0 through 7.

Physical metadata blocks 0 and 1 are excluded from this public
fault-injection interface.

`UbiStats` exposes process-wide read/program/erase and ECC-event counters.

These counters are observational and are not persistent device
statistics.

Persistent erase counts are available separately through `UbiInfo`.

## Backups, collection and compatibility

Backup and restore copy the entire physical image, including:

- OOB
- Mapping banks
- Spare contents
- Persisted wear state

The resulting image is checked for byte equality.

GC constructs a separate destination.

For a NAND source, it starts from a physical copy, erases logical blocks
through the mapping layer and rewrites retained records with translated
logical references.

Destination wear counts and physical mappings can change. Source bytes
remain unchanged.

The filesystem format remains version 4.

Legacy flat 1 MiB images still use the direct-offset backend.

New formatting creates mapped NAND images. Hardware inspection requires
the mapped format.

The current collector preserves all committed history. UBI remapping
does not itself provide retention-aware filesystem garbage collection.

## Remaining limits

- Single fixed-geometry logical volume.
- Custom metadata instead of native UBI EC/VID headers and volume tables.
- Two fixed mapping PEBs without retirement.
- One request thread; no concurrent mutation support.
- No voltage, timing, read-disturb or factory-bad-block distribution model.
- SECDED instead of modern BCH/LDPC controller behavior.
- No exhaustive physical power-loss guarantee.
- Host fsync is the durability boundary used by the simulation.
- The translation cache is not filesystem write-back caching.

See [TEST_PLAN.md](TEST_PLAN.md) for regression commands and planned fault
coverage.

See [RESULTS.md](RESULTS.md) for recorded validation status.