# tests

Tests that span libraries. Unit, property and fuzz tests for a single library live with that
library.

- `conformance/`: standards conformance and published test vectors.
- `interoperability/`: differential tests against independent implementations.
- `simulation/`: deterministic multi-endpoint scenarios with fault injection.
- `integration/`: QEMU, Hyper-V and real-hardware runs.

Subdirectories are created as the first tests of each kind are written.
