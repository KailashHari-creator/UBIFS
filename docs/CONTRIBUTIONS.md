# Team Contributions

## Team

| Member | Student ID |
|---|---|
| Kailash H | 2024A8PS0700G |
| Sarath C | 2023AAPS0228G |

## Kailash H — System design and implementation

- Designed the filesystem architecture and on-flash record format.
- Implemented serialization, metadata structures and integrity checks.
- Implemented filesystem operations, directory management, hard links
  and symbolic links.
- Implemented the simulated NAND/UBI layer, including flash programming
  constraints, erase operations, logical-to-physical mapping, ECC,
  bad-block handling and wear leveling.
- Implemented transactional persistence, journal recovery and the
  persisted wandering index.
- Implemented write-back caching and synchronization.
- Implemented version history, snapshots, backup, restore, garbage
  collection and history pruning.
- Implemented the FUSE interface, formatting and maintenance utilities.
- Developed the initial automated test framework and the Python
  filesystem observatory.

## Sarath C — Testing, verification and test-image preparation

- Created and extended the test suite to test for all implemented features.
- Executed the tests and checked observed outcomes against expected
  filesystem behaviour.
- Evaluated normal operations, boundary conditions, invalid operations
  and simulated failure scenarios covered by the test suite.
- Investigated test diagnostics and checked for regressions in the
  tested functionality.
- Created and initialized flash images for testing using the project's
  formatting utilities.
- Recorded the validation environment, test outcomes and limitations
  in `docs/RESULTS.md`.

## Division of responsibility

Kailash held primary responsibility for system architecture,
implementation and demonstration tooling.

Sarath held primary responsibility for the final test-suite,
test execution, verification, test-image preparation and results
documentation.

Flash-image preparation refers to generating images using the
implemented utilities; development of the formatter and simulated
storage layer is included under implementation.

## Validation scope

The recorded results apply to the tested source revision, workloads
and execution environment.

Testing checks the implementation against specified expectations
and simulated failure conditions. It does not establish the absence
of every possible bug or certify behaviour on physical NAND hardware.