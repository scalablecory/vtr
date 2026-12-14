# Changelog: cortex_m

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- First version (decision 0038): NVIC interrupt lines and the software trigger, a
  CMSDK-timer clock counted to 64 bits, a one-shot idle deadline, the main stack limit
  (MSPLIM), fault reports on their own stack, the CMSDK UART console and semihosting
  exit. Boots the constrained demo on QEMU `mps2-an505`.
- `vtr_unwind_capture` and `vtr_unwind_restore` for `vtr::unwind`'s EHABI unwinder
  (13j's E5): the restore sets the pc's Thumb bit and switches the stack pointer last.
