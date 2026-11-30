# Evaluation Results

## Validation status

Successful development demonstrations have been performed and the
comprehensive stress test suite has been recorded against the final
submission revision.

This document records actual logs from the test suite.

## Tested revision

| Item | Recorded value |
|---|---|
| Source commit | https://github.com/KailashHari-creator/UBIFS/commit/ac75ba5c07f8f828fa5693a24e454a1b3a878f27 |
| Test date | 30-11-2026 |
| Operating system | Ubuntu 24.04 under WSL |
| Compiler and version | gcc 13.3.0 |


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


## Final automated results

| Case | Status | Assertions | Time (ms) |
|---|---|---:|---:|
| FORMAT | PASS | 285 | 0.008 |
| FLASH | PASS | 293 | 43.521 |
| DATA | PASS | 399 | 302.260 |
| NAMESPACE | PASS | 321 | 307.848 |
| SYMLINK | PASS | 329 | 169.546 |
| CACHE | PASS | 311 | 132.742 |
| PRESSURE | PASS | 412 | 411.164 |
| CACHE-BENCH | PASS | 356 | 842.657 |
| INDEX | PASS | 320 | 76.259 |
| INODES | PASS | 928 | 829.160 |
| DIRENTS | PASS | 634 | 5546.142 |
| MAPPINGS | PASS | 612 | 308.245 |
| SNAPSHOTS | PASS | 288 | 635.056 |
| VOLUME | PASS | 325 | 1151.774 |
| HARDWARE | PASS | 366 | 1927.717 |
| RETENTION | PASS | 338 | 1384.538 |
| PRUNE-FULL | PASS | 611 | 1203.690 |
| JOURNAL | PASS | 291 | 92.108 |
| IO-RETRY | PASS | 301 | 97.613 |
| IO-FAIL | PASS | 412 | 666.223 |
| MODEL | PASS | 12937 | 14959.934 |

## Final assessment

We evaluated source revision using the automated C test
runner with seed `20261128` and `200` model operations.

The run completed with `21` passing cases, `0` failing cases,
`0` skipped cases and `21069` assertions.

Detailed case results and execution logs are referenced above.

These results cover the filesystem core and simulated NAND/UBI
behaviour exercised by the recorded tests. They do not establish
exhaustive correctness or physical NAND power-cut safety.

## Final-run evidence

- [Machine-readable test results](evidence/final-run/results.jsonl)
- [Complete console output](evidence/final-run/console.log)

Both files were captured from the same final test run.