# tests

Tests that span libraries. Unit, property and fuzz tests for a single library live with that
library.

- `conformance/`: standards conformance and published test vectors.
- `interoperability/`: differential tests against independent implementations.
  `tcp_differential.cpp` compares the native TCP with Linux's through a TAP device (ctest
  `tcp_differential_netns`, in a network namespace).
- `simulation/`: deterministic multi-endpoint scenarios with fault injection.
- `integration/`: QEMU, Hyper-V and real-hardware runs.
- `freestanding/`: kvm-x86_64 only. `probe.cpp` compiles the freestanding-capable libraries
  without a hosted runtime; `link_probe.cpp` links every compiled portable library and
  driver in whole against the UEFI runtime (no section garbage collection), so a missing
  runtime symbol fails in the library's own phase (`freestanding_link_probe_qemu`).

Subdirectories are created as the first tests of each kind are written.
