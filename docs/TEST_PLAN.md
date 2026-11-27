# Test Plan

## Objective

Validate correctness, failure handling and persistence across the supported
filesystem operations.

The test suite must distinguish expected resource exhaustion, unsupported
operations and actual corruption or implementation defects.

## Isolation

Destructive tests use disposable images and private mountpoints.

Existing demonstration images, backups and user-created images are
excluded from automatic destructive testing.

Random workloads record their seeds and operation sequences.

## Test categories

| Suite | Cases | Acceptance criterion |
|---|---|---|
| Serialization | Integer boundaries, field widths, malformed values, endian checks | Exact encoding or defined rejection |
| CRC | Known vectors, changed headers, changed payloads | Correct checksums and corruption detection |
| Flash | Page/block boundaries, busy pages, erasure | Correct data and no adjacent modification |
| I/O retry | EINTR, short reads/writes, zero progress | Correct progress or defined error without hanging |
| Namespace | Nested paths, repeated separators, dot components, invalid names | Correct lookup and rejection |
| File data | Empty, binary, unaligned, multi-page, append, gaps | Match reference contents and size |
| Truncation | Shrink, zero length, growth and rewriting | Correct retained prefix and zero-filled growth |
| Metadata | Ownership, permissions, timestamps, link counts | Match supported operation semantics |
| Capacity | Inode, mapping, snapshot and physical-page exhaustion | Defined failure and recoverable committed state |
| Index | Multiple tree levels, overwrites, insertions, truncation | Correct lookup and node reuse |
| Recovery | Remounts and incomplete transactions | Complete committed state without mixed publication |
| Corruption | CRC errors and semantically invalid records with valid CRC | Defined rejection or documented recovery |
| Versions | Writes and truncations across remounts | Exact earlier contents and sizes |
| Snapshots | Historical data and namespace, duplicate names, read-only views | Stable persisted state and rejected modifications |
| Backup | Equality, restore, existing destination, corrupt source | Verified output and unchanged source |
| Collection | Abandoned records, torn pages, relocation, watermarks | Garbage reclaimed and retained state preserved |
| FUSE | Normal commands, reopen, EOF, append, truncate, remount | Correct syscall-visible behavior |
| Randomized model | Seeded supported-operation sequences | No divergence from reference state |
| Memory safety | AddressSanitizer and UndefinedBehaviorSanitizer | No findings |

## Boundary values

Payload lengths and offsets include:

- 0 and 1
- 4031, 4032 and 4033
- Positions immediately before and after page boundaries
- Positions spanning several pages
- UINT32_MAX and UINT64_MAX where applicable
- Arithmetic combinations that would overflow

Index tests use fresh images containing files with 1, 4, 5, 16, 17, 64 and
65 logical data pages.

Each resource test distinguishes physical storage consumption from RAM
table capacity.

## Reference-model testing

Supported operations are mirrored in a separate reference directory or
byte-array model.

After successful operations, compare:

- File contents
- File sizes
- Directory names
- Supported metadata
- Expected error outcomes

Remounts are inserted throughout the workload.

Metadata semantics that are intentionally different, such as access-time
persistence, are tested against the documented project behavior.

## Fault injection

Inject failures at record-write and synchronization boundaries.

Include:

- Failure before any write
- Failure during a data record
- Failure during metadata or index records
- Failure before the commit
- Torn commit records
- Failure during final synchronization
- Interruption during backup or compaction output construction

Pre-commit interruption must not expose the incomplete transaction.

A failed final synchronization may leave either the old or newly committed
state. The recovered state must satisfy the documented transaction
boundary.

Process termination tests are separate from simulated torn writes and
I/O failures. They are not described as exhaustive physical power-cut tests.

## Backup and collection invariants

- Source image checksum remains unchanged.
- Backup and restored images are byte-identical.
- Existing destinations are not overwritten.
- Failed output construction does not publish a valid-looking incomplete
  destination.
- Current contents, metadata and namespace survive collection.
- Retained versions and snapshots remain readable.
- Record identities are not reused after abandoned records are removed.
- A clean image may legitimately reclaim zero pages.

## Unsupported operations

Unsupported operations must fail without silently changing filesystem
state.

Their rejection is recorded separately from failures of supported
operations.

## Evidence recorded per run

- Tested source commit
- Test-suite revision
- Compiler and sanitizer configuration
- Kernel and FUSE versions
- Test seed
- Operation and assertion counts
- Exit status
- Failure details and reproduction command
- Relevant image checksums

## Release criteria

1. A clean build succeeds with warnings treated as errors.
2. Baseline tests pass.
3. Deterministic boundary tests pass.
4. Randomized workloads match the reference model.
5. Fault-injection results satisfy the documented recovery semantics.
6. Versions and snapshots survive backup and collection.
7. No sanitizer findings remain.
8. Documentation matches the submitted implementation.
9. Remaining limitations are explicitly listed.

This document defines planned evaluation. Completed results are recorded
in RESULTS.md only after execution.