# Changelog: aarch64

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- First version (decision 0036): identity page tables, exception vectors with SIMD
  state saved, SP_EL0/SP_EL1 stacks with a guarded main stack, GICv2 and the v2m MSI
  frame, the generic timer clock, FEAT_RNG entropy, the PL011 console, PSCI and
  semihosting exit. Boots the M1 application on QEMU `virt`.
