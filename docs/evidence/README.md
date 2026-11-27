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

The unchanged leaf retained record ID 16. Unchanged mappings within the
affected leaf also retained their data-record references.

These observations demonstrate out-of-place updates and reuse of
unchanged branches in the recorded run.

The numerical slots are specific to that image and workload.

The detailed final result summary is maintained in ../RESULTS.md.