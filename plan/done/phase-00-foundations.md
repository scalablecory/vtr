# Phase 0: Foundations

Goal: make the decisions and build the scaffolding that everything else depends on, without
writing library code.

Design and process
- [x] Import the architecture proposal into `design/architecture.md` and split out
      `principles.md`, `requirements.md` and `performance-targets.md`.
- [x] Define the decision-record format and process in `design/decisions/`.
- [x] Define the research-record format (id, sources, observation, requirement, alternatives,
      verification, acceptance) and seed the register from the proposal's investigation leads.
      Each lead must be checked against its primary source before it is relied on.
- [x] Write the initial threat model.
- [x] Write down the library dependency rules in a form a tool can check.
- [x] Define the pay-for-use acceptance criteria and how they are measured.
- [x] Define the locality and ownership contract template that each library fills in.

Project decisions
- [x] License and contribution policy. Recorded in decision 0001: the license itself is the
      owner's choice and still pending; no external contributions until then.
- [x] Naming: project name, namespace, CMake target and package names, library names.
- [x] Versioning and release topology for independently versioned libraries in one repo.
- [x] Error-handling baseline: `std::expected` or a project type, and the exception policy per
      profile.
- [x] Supported compiler versions and the freestanding feature-probe matrix.
- [x] Where native targets get standard headers. A UEFI target (`x86_64-unknown-windows`)
      has no C++ headers of its own, and the host libstdc++ headers drag in glibc. Options:
      a freestanding libstdc++ or libc++ build, a project-supplied minimal set (`<coroutine>`,
      `<cstdint>`, `<span>`, `<expected>`, ...), or an ELF target converted to PE.
- [x] M1 target: architecture, QEMU machine type and boot method. Recommendation: x86-64,
      UEFI, VirtIO over PCI, single core, because it matches the KVM target the project
      cares most about and runs accelerated on an x86-64 development host. AArch64 `virt`
      follows in phase 8.

Build and tooling
- [x] Root CMake project, per-library target conventions, exported package configs.
- [x] Presets for hosted Linux (GCC and Clang), sanitizer variants and a freestanding
      cross-compile smoke target.
- [x] Test and benchmark framework choice. These are development tools, so third-party is
      acceptable; record the decision.
- [x] CI: build matrix, sanitizers, formatting, static analysis, dependency-rule check.
- [x] QEMU in CI: confirm the runner can launch QEMU and attach it to a host-side network
      where DHCP and multicast work (see Known risks). Confirmed on the development machine
      (`tests/integration/netns_probe.py`); the GitHub workflow is written but has not run,
      because the repository has no remote yet.
- [x] Footprint tooling: section sizes, link maps and symbol diffs between profiles.
- [x] Benchmark harness with reproducible configuration and recorded machine topology.

Exit criteria: an empty library added to the tree builds, tests, benchmarks, reports its
footprint and passes CI; a do-nothing QEMU job runs in CI; the decisions above are recorded.
