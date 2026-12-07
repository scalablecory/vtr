# Phase 3: Native boot on QEMU

Goal: reach a running executor on the M1 target with a serial console. Runs in parallel with
phases 4 and 5.

- [x] Startup code, linker script, static initialization and the freestanding C++ runtime
      support the toolchain requires.
- [x] Firmware handoff, memory-map validation, paging, exception handlers.
- [x] Interrupt controller, timer interrupt and a monotonic clock source feeding `time`.
- [x] Serial console as the out-of-band diagnostic channel.
- [x] A native backing-memory provider for `allocators`.
- [x] `pci` and `acpi` to the extent needed to find a VirtIO device.
- [x] DMA mapping interface.
- [x] Interrupt-to-executor completion handoff, real this time.
- [x] Image builder (first version) and a test runner that boots an image under QEMU and
      asserts on serial output.
- [x] Boot-stage timing.

Decision to close: platform abstraction (first cut, one architecture).

Exit criteria: a CI test boots an image whose coroutine tasks print timer ticks to the
serial console and then shuts the VM down cleanly.
