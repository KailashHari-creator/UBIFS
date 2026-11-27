# Evaluation Results

## Validation status

Final validation is pending.

Successful development demonstrations have been performed, but the
comprehensive stress suite has not yet been recorded against the final
submission revision.

This document must be updated using actual logs. Planned tests are not
counted as passed tests.

## Tested revision

| Item | Recorded value |
|---|---|
| Source commit | [fill after freezing the tested source] |
| Test-suite commit/revision | [fill] |
| Test date | [fill] |
| Operating system | [fill] |
| WSL version, if applicable | [fill] |
| Kernel | [fill] |
| Compiler and version | [fill] |
| GNU Make version | [fill] |
| FUSE version | [fill] |
| Build flags | [fill] |

## Development demonstrations

The following behaviors were observed during development. These entries
do not replace the final automated results.

| Demonstration | Observation |
|---|---|
| Live FUSE access | Files and directories were accessed using Linux commands |
| Remount persistence | Written contents remained available after remounting |
| Wandering index | An affected data page, leaf and root moved while another leaf retained its location |
| Version history | Earlier committed file contents were readable |
| Named snapshots | Historical contents and namespace were accessible read-only |
| Backup/restore | Backup and restored images were reported to work |
| Offline collection | Compacted images were reported to work |

Original logs and captured commit information, where available, belong
under evidence/.

## Final automated results

| Suite | Status | Seed/cases | Log or evidence |
|---|---|---|---|
| Clean build | NOT RUN | — | — |
| Baseline tests | NOT RECORDED | — | — |
| Sanitizer tests | NOT RECORDED | — | — |
| Encoding and CRC boundaries | NOT RUN | — | — |
| Flash and I/O retry tests | NOT RUN | — | — |
| Namespace tests | NOT RUN | — | — |
| File-data model tests | NOT RUN | — | — |
| Capacity/exhaustion tests | NOT RUN | — | — |
| Multi-level index tests | NOT RUN | — | — |
| Recovery/fault injection | NOT RUN | — | — |
| Corruption tests | NOT RUN | — | — |
| Version/snapshot tests | NOT RECORDED | — | — |
| Backup/restore tests | NOT RECORDED | — | — |
| Collection tests | NOT RECORDED | — | — |
| FUSE integration tests | NOT RECORDED | — | — |
| Randomized stress tests | NOT RUN | — | — |

Replace these statuses only after the corresponding run has completed.

## Failure and repair log

| Issue | Reproduction | Cause | Fix commit | Retest result |
|---|---|---|---|---|
| [fill when applicable] | | | | |

Failures found during testing should remain documented after correction.

## Backup and collection measurements

| Image | SHA256 | Occupied pages | Reclaimed pages | Validation result |
|---|---|---:|---:|---|
| Source | [fill] | [fill] | — | [fill] |
| Backup | [fill] | [fill] | — | [fill] |
| Restored | [fill] | [fill] | — | [fill] |
| Compacted | [fill] | [fill] | [fill] | [fill] |

Backup and restore should preserve complete-image equality. Compaction
changes physical placement, so its image checksum is expected to differ.

## Performance measurements

Performance numbers are included only if measured with a documented
workload and environment.

| Workload | Operations/data size | Elapsed time | Notes |
|---|---:|---:|---|
| [fill if measured] | | | |

The implementation prioritizes inspectability and correctness. These
measurements are not presented as native UBIFS benchmarks.

## Final assessment

[After testing, summarize the passed suites, remaining failures and
practical limits supported by the recorded evidence.]

The results apply to the tested revision and environment. They do not
establish full POSIX compliance or exhaustive physical flash crash safety.