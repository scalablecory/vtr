# tests

Tests that span libraries. Unit, property, simulation and fuzz tests for a single library
live with that library (`libraries/<area>/<name>/tests/`, `fuzz/`); the simulated twins of
compositions live with the composition (`examples/<name>/sim.cpp`); standards conformance
is tracked in the compliance matrices (`research/protocols/compliance/`), each row naming
the test that proves it.

- `freestanding/`: kvm-x86_64 only. `probe.cpp` compiles the freestanding-capable libraries
  without a hosted runtime; `link_probe.cpp` links every compiled portable library and
  driver in whole against the UEFI runtime (no section garbage collection), so a missing
  runtime symbol fails in the library's own phase (`freestanding_link_probe_qemu`).
- `interoperability/`: differential tests against independent implementations.
  `tcp_differential.cpp` compares the native TCP with Linux's through a TAP device (ctest
  `tcp_differential_netns`, in a network namespace): the M1 feature set (phase 6c), and
  timestamps and PAWS, SACK and D-SACK, ECN (phase 9); each scenario over IPv4 and IPv6.
- `integration/`: `netns_probe.py`, the phase 0 check that a machine can build the M1 test
  network without root (user and network namespace, TAP, dnsmasq, QEMU on the smoke
  image); `tools/ci.sh` runs it. The QEMU and namespace tests of the compositions are
  registered with the compositions themselves.

A new kind of cross-library test gets its directory here when its first test is written.

`audio-model/` contains a test-only executable model of the proposed audio/filter
contracts and high-precision circuit fixtures. `smartvektor_model_test` verifies
software feasibility using the independently shipped `signal-filter` kernel;
its frame/stream/crossfade adapters remain test-only. It does not implement the
generic streaming framework or establish ZO fidelity.

The same target additionally checks allocation-free composition of the public
WAV/conversion/design/cascade components. The runnable file processor and its
shared memory-I/O twin live in `examples/smartvektor-wav/`.

## Large test files

The largest test files (`tcp_test`, `netstack_ipv4_test`, `http_test`, `mdns_test`,
`dhcp_test`, `examples/web-app/sim.cpp`) are not split: compliance matrices cite their test
binaries, and a case is found by name (`tools/check.py list "<prefix>: <words>"`). Each
opens with an index of its sections, and each section with a `// --- ` banner.
