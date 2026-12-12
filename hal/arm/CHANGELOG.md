# Changelog: arm

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0

- First version (phase 13b): the GICv2 (GIC-400) distributor, CPU interface and v2m MSI
  frame and the PL011 UART, moved from `hal/aarch64` (decision 0059) because the
  Raspberry Pi 4 and the ZynqMP use them too. New: SGIs (`send_sgi`, `send_sgi_self`),
  wired SPIs decoded from the binding (`decode_spi`), the IAR handed to the caller for
  lines it does not claim; the PL011's baud divisors, interrupts and error flags, and
  `port`/`stream`, an interrupt-driven `io::byte_stream` with BREAK as end of stream.
  Register-model tests and the stream contract suite; booted on QEMU raspi3b, raspi4b
  and virt by `platforms/aarch64-kernel`.
