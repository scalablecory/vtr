# barrier

Status: experimental (0.1.0). Decisions 0025, 0095.

The ordering a driver needs between the CPU and a bus-master device: three barriers,
`dma_wmb`, `dma_rmb` and `dma_mb`, with each architecture's instruction (Linux's
`dma_*mb`). Every vtr driver with DMA rings orders its descriptors, ownership words and
doorbells with these and nothing else. It is not a CPU-to-CPU barrier (that is
`std::atomic_thread_fence`), and it does no cache maintenance (that is the DMA domain's
map and unmap, decision 0039).

- AArch64: outer-shareable DMBs (`dmb oshst`, `dmb oshld`, `dmb osh`): a bus master is
  an observer in the outer-shareable domain, which the C++ fences (`dmb ish*`) do not
  order for.
- x86-64: compiler barriers, and `mfence` for a store followed by a load.
- RISC-V: fences with the I/O bits; 32-bit Arm: `dmb sy`.
- A test seam: with `VTR_BARRIER_TRACE` each call counts itself, and a register model's
  `doorbell_check` says whether a store-ordering barrier came before each doorbell.

Untrusted input: none (no input).
Footprint gate: `barrier_footprint`

## Where it lives, and why
`hal/barrier`, a driver component: it is inline assembly, which decision 0025 allows only
in `hal/` and `platforms/`, and the ring drivers (`hal/cadence`, `hal/dwc2`, `hal/e1000`,
`hal/nvme`, `hal/virtio`, `hal/xhci`) are drivers, which may depend on drivers but not on
a machine backend. `machine` (portable) could not hold it. Decision 0095 has the
alternatives, among them barriers supplied by the bus or DMA-domain type.

## API
`vtr/barrier/dma.hpp` (`vtr::barrier`):
- `dma_wmb()`: earlier stores before later stores. Between what the device will read and
  the word, index or doorbell that hands it over.
- `dma_rmb()`: earlier loads before later loads and stores. After the word, index or
  status that says the device is done, before reading what it wrote; and before the
  store that hands back a slot or buffer the CPU has read.
- `dma_mb()`: everything before everything. A store, then a load that decides what to do
  (whether the device needs a notification or a restart).
- With `VTR_BARRIER_TRACE`: `trace` (`wmb`, `rmb`, `mb` counts) and `doorbell_check`
  (`ordered()`: a `dma_wmb` or `dma_mb` ran since the previous call or construction).

Decision 0095 item 3 says where each goes in a ring driver; the drivers' header comments
say where they put them.

## Files
- `include/vtr/barrier/dma.hpp`: the three barriers and the test trace.
- `tests/barrier_test.cpp`: the trace and `doorbell_check`.
- `tests/asm_check.py`, `tests/asm_probe.cpp`: `barrier_asm_check`, the instructions per
  target and the source scan of the drivers that use them.

## Ownership, cancellation, allocation
None: inline functions, no state outside `VTR_BARRIER_TRACE` builds.

## Limits and frames
None. Each barrier is one instruction (or none, on x86-64's `dma_wmb` and `dma_rmb`).

## Known hazards
- A missing `dma_rmb` is caught by no test: a register model cannot see the CPU's loads,
  and QEMU's TCG executes every DMB as a host barrier of the same kind, ignoring the
  domain. The source scan only says no other barrier is used.
- The shareability domain is not testable anywhere in this tree (TCG, KVM and the models
  all behave as if `ish` were `osh`); `barrier_asm_check` checks the instructions instead.
  Physical hardware is phase 15.
- `VTR_BARRIER_TRACE` adds a counter increment to each barrier; it is a test target's
  definition only. A translation unit built with it and one without, in one program,
  would break the one-definition rule.

## Not supported
- Targets other than AArch64, x86-64, RISC-V and 32-bit Arm get a sequentially consistent
  C++ fence, unproven for a device.
- DSB-strength ordering (completion before a non-memory side effect, such as `wfi` or a
  power state): the machine code has its own (`hal/aarch64`'s `cpu.hpp`).

## Verification
- `barrier_test`: each barrier counts once; `doorbell_check` accepts a `dma_wmb` or
  `dma_mb` since the last doorbell and refuses `dma_rmb` or nothing.
- `barrier_asm_check` (clang-20, -O2): the instruction of each barrier on AArch64,
  x86-64, RV32 and Armv8-M; the virtqueue's publish (`dmb oshld; dmb oshst`),
  notification check (`dmb osh`) and used-index read (`dmb oshld`) as compiled for
  AArch64; and every `hal/` component depending on `barrier` uses no other barrier and
  calls at least one.
- The drivers' register models (`VTR_BARRIER_TRACE` in `e1000_test`, `nvme_test`,
  `virtio_test`, `virtio_blk_test`, `xhci_test`, `cadence_gem_test`, `dwc2_test`) fail a
  doorbell with no store-ordering barrier since the last one.
- Mutations (`tools/mutate.py`), each killed:

| File | Mutation | Test |
|---|---|---|
| `include/vtr/barrier/dma.hpp` | `dmb oshst` to `dmb ishst` | `barrier_asm_check` |
| `include/vtr/barrier/dma.hpp` | `dmb oshld` to `dmb ishld` | `barrier_asm_check` |
| `include/vtr/barrier/dma.hpp` | `dmb osh"` to `dmb ish"` | `barrier_asm_check` |
| `include/vtr/barrier/dma.hpp` | `++trace.wmb;` removed | `barrier_test` |
| `hal/e1000/.../nic.hpp` | the transmit tail's `dma_wmb` removed | `e1000_test` |
| `hal/e1000/.../nic.hpp` | the receive refill tail's `dma_wmb` removed | `e1000_test` |
| `hal/nvme/.../nvme.hpp` | the I/O submission `dma_wmb` removed | `nvme_test` |
| `hal/nvme/.../nvme.hpp` | the admin submission `dma_wmb` removed | `nvme_test` |
| `hal/virtio/.../virtqueue.hpp` | publish's `dma_wmb` removed | `virtio_test` |
| `hal/xhci/.../xhci.hpp` | both of a TD's `dma_wmb`s (before the cycle bit, before the doorbell) removed | `xhci_test` |
| `hal/cadence/.../gem.hpp` | both of a transmit's `dma_wmb`s (before ownership, before the start) removed | `cadence_gem_test` |
| `hal/dwc2/.../dwc2.hpp` | the channel enable's `dma_wmb` removed | `dwc2_test` |
| `hal/nvme/.../nvme.hpp` | a `dma_rmb` back to `std::atomic_thread_fence` | `barrier_asm_check` |

Survivors, by design: a model sees doorbells, not stores, so where a driver puts two
`dma_wmb`s before one doorbell (the body before the ownership word, that word before the
doorbell: xHCI's TDs and commands, GEM's transmit) removing either one alone survives;
removing both is killed (above). `dma_mb` (virtio's notification check) and every
`dma_rmb` order a load, which no model can see: removing virtio's `dma_mb` survives
`virtio_blk_test`. Those are held by `barrier_asm_check` and review only.

## Benchmarks
See below (`barrier_bench`).
