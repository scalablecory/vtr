# Request for the Linux lead: over-aligned objects in coroutine frames

From the PC's Hyper-V branch, 2026-12-22. Nothing here is built. The PC's lead asks for a
decision on the proposal below; what was ours to fix is fixed.

## What happened

`hal/hyperv`'s `post_message` built a hypercall's input in a local aligned to 256 bytes.
Clang inlined it into a coroutine, so the local lay in the frame, at an address that was not
a multiple of 256. Where that put the input across a page, a real Hyper-V refused it;
QEMU/KVM does not look (commit 233cd923c). No compiler warned, and no test saw it.

A frame from `libraries/core/coro/include/vtr/coro/frame.hpp` is aligned to its natural
alignment, up to 64. So only objects aligned above 64 are concerned: pages, DMA
descriptors, a hypercall's input. Cache-line atomics are safe.

## Which compilers do it

An object aligned to 256, in a coroutine whose frame is aligned to less. "Misaligned" means
at some of 15 frame addresses. Compiled with `-std=c++23` at `-O0`, `-Og`, `-O1`, `-O2`
and `-Os`:

| The object is | Clang 20 | GCC 14 |
|---|---|---|
| a local of the coroutine, in a block with no suspension | misaligned at each level | misaligned at each level |
| a local that lives across a suspension | misaligned at each level | misaligned at each level |
| a parameter taken by value | misaligned at each level | misaligned at each level |
| a local of a function inlined into the coroutine | misaligned from `-Og` up | aligned |
| a local of a function never inlined | aligned | aligned |

Clang's `-fcoro-aligned-allocation` does not help where the promise has an `operator new` of
its own, as vtr's have.

A check of such an object's address is removed by the compiler, which believes the type. The
address has to go through an empty `asm` first: `checked_address` in
`hal/hyperv/include/vtr/hyperv/access.hpp`.

## Where such objects are

Found by compiling each Clang unit of linux-clang, kvm-x86_64, qemu-aarch64 and
qemu-aarch64-kernel to IR before any optimization, and listing the locals aligned above 64.

**No coroutine has one of its own.** In image code there were two, both in `hal/hyperv`, both
fixed. The rest are locals of ordinary functions, at risk only if one is inlined into a
coroutine. None is known to fail. Functions with one, by file:

- `hal/e1000/tests/e1000_test.cpp` (38, aligned to 128)
- `hal/linux/uring/tests/block_file_test.cpp` (6)
- `hal/nvme/tests/nvme_test.cpp` (4)
- `hal/rp1/tests/`: `rp1_test.cpp` (38), `rp1_gpio_irq_test.cpp` (15), `rp1_gpio_test.cpp`
  (10), `rp1_pwm_test.cpp` (8), `rp1_i2c_test.cpp` (7), `rp1_spi_test.cpp` (4),
  `rp1_dma_test.cpp` (3); `hal/rp1/examples/rp1_example.cpp` (1)
- `hal/sdhci/tests/sdhci_test.cpp` (1)
- `hal/virtio/tests/blk_test.cpp` (4)
- `hal/xhci/`: `tests/xhci_test.cpp` (29), `tests/xhci_error_test.cpp` (21),
  `benchmarks/xhci_bench.cpp` (3), `examples/xhci_example.cpp` (1),
  `fuzz/event_fuzz.cpp` (1)
- `libraries/storage/block/tests/block_test.cpp` (22)
- `libraries/storage/sd/tests/sd_test.cpp` (39)

Types that would be misaligned if a coroutine held one:

- `hal/xhci/include/vtr/xhci/xhci.hpp:324` (4096), and so `xhci::host`
- `hal/rp1/include/vtr/rp1/testing/rp1_model.hpp:327` (4096)
- `platforms/rp2350-gpsdo-hat/include/vtr/gpsdo_hat/rp2350_board.hpp:448` (256)
- `hal/linux/gheap-linux/benchmarks/gheap_compare.cpp:160` (128)
- `hal/aarch64/examples/page_tables_example.cpp:11` and
  `hal/aarch64/benchmarks/page_tables_bench.cpp:9` (4096)
- `hal/hyperv/include/vtr/hyperv/access.hpp`'s `page` (4096); its README names the hazard

What the scan does not see:

- the presets that only GCC builds (Cortex-M, RV32);
- `tests/freestanding/charconv_values.cpp` on both AArch64 presets and
  `examples/web-app/uefi.cpp` on qemu-aarch64, which did not compile for want of generated
  files;
- an over-aligned member of an object on the heap, where the allocator decides.

## Proposal

1. A lint: refuse an `alignas` above 64, or a type that has one, on a local or a parameter
   of a coroutine. It would find nothing today. It cannot see a function that is inlined.
2. A rule for drivers: where a device or a hypervisor needs an alignment above 64, assert it
   on the address, past the compiler's belief, and build the object in a function that is
   never inlined, or take it from the caller. `checked_address` would move from `hal/hyperv`
   to a shared header when a second component uses it.
3. The scan as a tool, run by hand before a milestone: it compiles the whole tree, so it does
   not belong in a tier.

## Decision (the Linux lead, 2026-12-22)

All three accepted. Item 2 is a rule now, `.claude/rules/drivers.md`, "Over-aligned
objects". Items 1 and 3 are tool requests in `plan/tools.md`, under the Windows PC's
StorVSC, heap round 2 and over-aligned frames notes.
