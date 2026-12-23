# 0008: Test, benchmark and fuzzing tools

- Status: accepted
- Date: 2026-12-06
- Phase: 0
- Governs: `tools/bench/`, `tools/netns/tcp_control.py`, `tools/testing/`

## Context
Tests must run on the host and, for freestanding libraries, inside a bootable image without
a hosted runtime. Third-party test tools are allowed (development tools) but need a record.

## Alternatives
- Catch2 / doctest / GoogleTest: mature, but hosted-only (exceptions, iostreams), and would
  have to be fetched or vendored (0001 forbids vendoring for now).
- A minimal in-tree harness: test registration, `CHECK`/`REQUIRE`, filtering. About 200
  lines, works freestanding when given an output function.
- Fuzzing: libFuzzer ships with Clang 20 (`-fsanitize=fuzzer`).

## Decision
- `tools/testing` (`vtr::testing`): in-tree harness. A test binary takes an optional
  substring filter and `--list`. ctest registers one test per binary.
- `tools/bench` (`vtr::bench`): in-tree microbenchmark harness that prints the machine
  header required by performance-targets.md.
- Fuzzing: libFuzzer from Clang 20 in the `linux-fuzz` preset. Each fuzz target also builds
  as a corpus-replay test in normal presets.
- External peers used as tools, not linked: curl, wget, python3 `http.client`, dig,
  dnsmasq, tcpdump, socat, QEMU, OVMF.

## Consequences
No dependency downloads during the build. Revisit if the harness grows beyond its scope.
