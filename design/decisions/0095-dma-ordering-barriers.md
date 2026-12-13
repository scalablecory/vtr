# 0095: DMA ordering barriers: outer-shareable DMB, one header

- Status: proposed
- Date: 2026-12-13
- Phase: 13h (A5)
- Governs: `hal/barrier/`, `hal/cadence/include/vtr/cadence/gem.hpp`, `hal/dwc2/include/vtr/dwc2/dwc2.hpp`, `hal/e1000/include/vtr/e1000/nic.hpp`, `hal/nvme/include/vtr/nvme/nvme.hpp`, `hal/virtio/include/vtr/virtio/virtqueue.hpp`, `hal/virtio/include/vtr/virtio/pci_transport.hpp`, `hal/xhci/include/vtr/xhci/xhci.hpp`

## Context

A driver with DMA rings shares Normal memory (descriptors, rings, buffers) with a bus
master and tells it about them through Device-memory registers (doorbells, tails, enable
bits). Two idioms were in the tree (review 2026-12-13-agent-workability, AW-17/AW-18,
areas/06 finding 4): `hal/cadence`'s GEM used private `dmb oshst`/`oshld`/`osh` helpers,
arguing that a C++ fence does not order for a device on AArch64; xHCI, NVMe, the Intel
gigabit NICs and virtio used `std::atomic_thread_fence`, which GCC and clang compile to
`dmb ishst`/`ishld`/`ish` there (release, acquire, seq_cst). The xHCI header cited NVMe
for its fence. Nothing in the tree said which was right.

What the Arm ARM (DDI 0487) and Linux say:

- A DMB orders the explicit memory accesses before it against those after it, Normal and
  Device alike, as seen by the observers in the shareability domain its option names
  (ISH: the inner-shareable domain; OSH: outer-shareable; SY: the full system). The
  `ST` variants order stores against stores; the `LD` variants order loads against
  later loads and stores.
- The CPUs of a cluster share the inner-shareable domain. A bus master outside the CPUs
  (a NIC, an NVMe drive behind PCIe, a USB controller) is an observer in the
  outer-shareable domain. An inner-shareable barrier does not order for it
  architecturally, even where an implementation makes the two domains the same.
- Linux on arm64 (arch/arm64/include/asm/barrier.h and io.h, read 2026-12-13):
  `dma_wmb()` is `dmb oshst`, `dma_rmb()` is `dmb oshld`, `dma_mb()` is `dmb osh`; the
  CPU-to-CPU `smp_*` barriers are the `ish` ones; `writel()` puts `dma_wmb()` before
  the store (`__iowmb`) and `readl()` puts `dma_rmb()` after the load (`__iormb`). The
  `dsb` forms (`wmb()`, `rmb()`, `mb()`) are for ordering against things other than
  memory observers (completion before a non-memory side effect), not for ring ordering.
- x86-64 (TSO): stores are not reordered with older stores, loads not with older loads
  or later stores, for write-back memory and for uncached registers; only a store
  followed by a load can be reordered (mfence orders it).

So GEM's idiom is right and the C++ fences were wrong on AArch64 for real bus masters.
They were right enough for QEMU's emulated devices (a host thread observes like another
CPU) and for KVM, which is why nothing failed.

Why no test can show the difference: under TCG, QEMU translates every DMB to a host
memory barrier of the same kind (load, store or full) and ignores the shareability
domain; device emulation runs on the vCPU thread at the MMIO access. Under KVM the
device is a host thread. The register models in the tests are host code called at the
doorbell. In all three an `ish` barrier behaves as an `osh` one, so the domain can only
be checked in the instructions emitted.

## Alternatives

1. **Keep the C++ fences.** Correct for CPUs and for the emulated devices; wrong for the
   hardware the drivers are written for (the ZynqMP's GEM, the Pi 4's VL805 xHCI, NVMe
   on PCIe), architecturally. Free.
2. **`dsb` before every doorbell** (Linux's pre-2019 arm64 `writel`). Correct, and
   waits for completion where only order is needed: slower on every doorbell.
3. **Outer-shareable DMBs, in one header every ring driver uses** (Linux's current
   idiom). Correct; the same cost as the fences on the cores we target.
4. **Barriers supplied by the bus or DMA-domain type** (`regs.hpp`: "barriers are the
   bus's policy"; the review's suggestion of `machine::dma_wmb` from the backend). The
   model could then record them, but every bus, domain and model changes, and the
   `machine` library is portable (no assembly). Not now.

## Decision

Alternative 3.

- **1. One header.** `hal/barrier` (`vtr/barrier/dma.hpp`, `vtr::barrier`) holds
  `dma_wmb()`, `dma_rmb()` and `dma_mb()`, the only way a driver orders memory for a
  device. A `hal/` component that depends on `barrier` uses no `std::atomic_*_fence`,
  `dmb`, `dsb` or `mfence` of its own (`barrier_asm_check` scans them).
- **2. Instructions.** AArch64: `dmb oshst`, `dmb oshld`, `dmb osh`. x86-64: a compiler
  barrier, a compiler barrier, `mfence`. RISC-V: `fence w,ow`, `fence ir,iorw`,
  `fence iorw,iorw`. 32-bit Arm: `dmb sy` for all three. Any other target: a
  sequentially consistent fence, and a device there is unproven (phase 15).
- **3. Where they go.**
  - Publish: `dma_wmb` between what the device will read (a descriptor's body, a ring
    entry, a buffer) and the store that hands it over (an ownership word, a cycle bit,
    an index), and again before the doorbell, tail or enable register write that
    follows. Rings zeroed at init are followed by a `dma_wmb` before the register that
    gives them to the device.
  - Consume: `dma_rmb` between reading the word, index or status that says the device
    is done and reading what it wrote.
  - Return: `dma_rmb` before the store that hands a slot or buffer the CPU has read
    back to the device (a refill, a completion-queue head, ERDP, a resubmitted read
    buffer); `dmb oshld` orders those loads before the later store. One per batch, at
    the hand-back point.
  - A store and then a load that decides what to do (virtio's notification check,
    GEM's receive restart, virtio's used-event re-check): `dma_mb`.
- **4. Tests.** With `VTR_BARRIER_TRACE` defined (a test target's compile definition)
  each barrier also counts itself, and the register models of every ring driver (e1000,
  NVMe, virtio net and blk, xHCI, GEM, DWC2) record a violation for a doorbell with no
  `dma_wmb` or `dma_mb` since the previous one. `barrier_asm_check` compiles the barriers
  for AArch64, x86-64, RV32 and Armv8-M and checks each instruction, and the virtqueue's
  publish, notification check and used-index read as compiled for AArch64.

## Consequences

- One place to change if a target needs something else (a non-coherent interconnect, a
  CPU with a weaker model).
- The barrier count rose slightly: the "return" barriers (item 3) are new in e1000,
  NVMe, xHCI, virtio, DWC2 and GEM's receive refill; on x86-64 they cost nothing, on
  AArch64 one `dmb oshld` per batch or submission.
- A missing consume or return barrier (`dma_rmb`) is caught by no test: a model cannot
  see the CPU's loads, and TCG cannot tell. Only review and the source scan keep them.
- `hal/bcm2835` (the legacy DMA engine) and `hal/lan95xx` were left to their own
  workers (A5 open sub-items); the BCM DMA's control blocks go to the device through the
  domain's map, whose cache maintenance ends in `dsb sy` on the Pi, but a coherent
  domain would have no barrier.
- Revisit if a board's interconnect needs a DSB before a doorbell (a device whose
  register writes are posted ahead of memory writes in a way the Arm ARM's ordering
  does not cover), or if the bus or domain types take over barriers (alternative 4).

## Evidence

- Linux arm64 barrier.h and io.h, as quoted above (torvalds/linux master, 2026-12-13).
- `barrier_asm_check` output (clang-20, -O2), 2026-12-13: AArch64 `dmb oshst`, `dmb
  oshld`, `dmb osh`; virtqueue publish `dmb oshld; dmb oshst`, needs_notify `dmb osh`,
  has_used `dmb oshld`; x86-64 nothing, nothing, `mfence`; RV32 `fence w, ow`, `fence ir,
  iorw`, `fence`; Armv8-M `dmb sy`.
