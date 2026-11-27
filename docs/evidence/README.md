# Evaluation Evidence

This directory contains selected evidence supporting the project report.

Complete generated logs belong under artifacts/ during development.

Selected relevant results are copied here for submission.

## Evidence index

| File | Purpose | Tested revision |
|---|---|---|
| wandering-before.txt | Persisted index before a single-byte overwrite | Not captured in the original transcript |
| wandering-after.txt | Persisted index after the overwrite | Not captured in the original transcript |
| [additional evidence] | [purpose] | [commit] |

## Wandering-tree observation

The captured comparison shows:

| Item | Before | After |
|---|---:|---:|
| Root slot | 32 | 38 |
| Affected leaf slot | 30 | 37 |
| Unchanged leaf slot | 31 | 31 |
| Data slot for logical page 0 | 24 | 35 |

The unchanged leaf retained record ID 16.

Unchanged mappings within the affected leaf also retained their
data-record references.

These observations demonstrate out-of-place updates and reuse of
unchanged branches in the recorded run.

The numerical slots are specific to that image and workload.

Filesystem slot references are logical volume addresses. A NAND image's
UBI mapping separately determines their physical locations.

The detailed final result summary is maintained in
[RESULTS.md](../RESULTS.md).

## Hardware evidence to capture

Recorded the tested source commit with:

- Complete `test_ubi` output and exit status.
- Hardware mapping and erase counts before and after relocation.
- Single-bit correction and double-bit detection results.
- Defined failure after spare exhaustion, with unchanged readable contents.
- Backup/restore hashes including the complete physical image.
- GC results and an unchanged source-image hash.
- Live FUSE commands using a newly formatted NAND image.




## Extension evidence to capture

- New tests/test_features.c output and tested source commit.
- Buffered reads/stat before sync and persisted state after sync/remount.
- FUSE hard links, symlinks, rename and open-file unlink behavior.
- Pruning output, retained snapshot comparisons and unchanged source hashes.
- Deferred-write failure and recovery results.
