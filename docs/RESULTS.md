# Evaluation Results

## Validation status

Final validation is pending.

Successful development demonstrations have been performed, but the
comprehensive stress suite has not yet been recorded against the final
submission revision.

This document must be updated using actual logs.

Planned tests are not counted as passed tests.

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
| GNU Make version, if used | [fill] |
| FUSE version | [fill] |
| Build flags | [fill] |

## Development demonstrations

The following behaviors were observed during development.

These entries do not replace the final automated results.

| Demonstration | Observation |
|---|---|
| Live FUSE access | Files and directories were accessed using Linux commands |
| Remount persistence | Written contents remained available after remounting |
| Wandering index | An affected data page, leaf and root moved while another leaf retained its location |
| Version history | Earlier committed file contents were readable |
| Named snapshots | Historical contents and namespace were accessible read-only |
| Backup/restore | Backup and restored images were reported to work |
| Offline collection | Compacted images were reported to work |
| NAND/UBI regression | Dedicated test passed during development; final local evidence pending |
| ECC | One injected bit was corrected; two bits in one chunk were rejected |
| Remapping and retirement | Logical contents survived scrubbing and mapped-block retirement |
| Wear leveling | Development workload reported erase-count spread 5 across healthy data-pool blocks |
| Spare exhaustion | ENOSPC was returned while existing committed data remained readable |

Original logs and captured commit information, where available, belong
under evidence/.

## Hardware-batch development validation

The hardware batch was prepared against source commit:

```text
b7489547a99fb4d0f8d35e5ab7700adbd8384079
```

with `ubi-hardware.patch` applied.

Patch SHA256:

```text
f1b257f0b7996fe55ab57cb4fd821fc5decbbc410a8d09c0b2ee0cd786f85929
```

Development checks used GCC 14.2.0 on Linux x86_64 with C11 and:

```text
-Wall -Wextra -Wpedantic -Werror -O1 -g
```

The dedicated hardware test also ran with AddressSanitizer and
UndefinedBehaviorSanitizer.

Leak detection was disabled for that run because the execution
environment prevented LeakSanitizer operation.

Observed hardware-regression output:

```text
PASS: ECC, remapping, retirement, wear leveling, metadata rotation, snapshots and spare exhaustion. Erase spread=5, corrected=1
```

Physical backup/restore, torn-page handling, relocation and collection
were also checked during development.

This is a development record, not a final submission test report.

The final run must capture the committed revision, environment and
reproducible logs.

The development environment did not provide `/dev/fuse`.

Live FUSE validation of the hardware batch must be recorded from the
Ubuntu/WSL setup.

Earlier live FUSE demonstrations predate this storage batch.

## Final automated results

| Suite | Status | Seed/cases | Log or evidence |
|---|---|---|---|
| Clean build | NOT RUN | — | — |
| Baseline tests | NOT RECORDED | — | — |
| Sanitizer tests | NOT RECORDED | — | — |
| Encoding and CRC boundaries | NOT RUN | — | — |
| Flash and I/O retry tests | NOT RUN | — | — |
| UBI/NAND hardware regression | NOT RECORDED FOR FINAL REVISION | — | Development result above |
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

Backup and restore should preserve complete-image equality.

Compaction changes physical placement, so its image checksum is expected
to differ.

## Performance measurements

Performance numbers are included only if measured with a documented
workload and environment.

| Workload | Operations/data size | Elapsed time | Notes |
|---|---:|---:|---|
| [fill if measured] | | | |

The implementation prioritizes inspectability and correctness.

These measurements are not presented as native UBIFS benchmarks.

## Final assessment

[After testing, summarize the passed suites, remaining failures and
practical limits supported by the recorded evidence.]

The results apply to the tested revision and environment.

They do not establish full POSIX compliance or exhaustive physical flash
crash safety.


## Namespace and write-back development validation

The extension was developed against commit
1ff67ad88194360b642eaca811f86254a3d9ba2c (UBIFS v1.1).

Strict compilation and development regression checks covered existing
encoding/create/write tests, new namespace/write-back tests, hardware tests,
offline pruning, snapshot preservation, GC and backup/restore. The new core
tests were also checked with AddressSanitizer and UndefinedBehaviorSanitizer;
LeakSanitizer was disabled because of the development environment.

Live FUSE execution remains to be recorded on Ubuntu/WSL. Final source
commit, logs, workload counts and performance measurements remain pending.
The one-run updater validates its temporary build before installing changes;
its success does not establish exhaustive fault-injection coverage.
