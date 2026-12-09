# Changelog: mps2-an505

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- First version (decision 0038): the constrained profile's composition root on QEMU
  `mps2-an505` (Cortex-M33, Secure). It provides the vector table, reset, the linker
  script, the C/C++ runtime and fixed coroutine frame pools with no fallback. The demo
  and the stack-overflow and frame-exhaustion images run under `qemu-system-arm`.
