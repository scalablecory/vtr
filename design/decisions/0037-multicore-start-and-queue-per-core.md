# 0037: Multicore start, per-core state and one VirtIO queue pair per core

- Status: accepted (decided by Claude under the owner's 2026-12-09 delegation). The
  per-core frame pools (`core_frames.cpp`) are replaced by 0040 (accepted
  2026-12-10): the default pool's per-CPU state, indexed by `vtr_cpu_index()`.
- Date: 2026-12-09
- Phase: 8
- Governs: `examples/multiqueue-echo/`, `examples/multiqueue-http/`, `hal/aarch64/`,
  `hal/arm/`, `hal/virtio/`, `hal/x86_64/`, `libraries/net/netstack/`,
  `libraries/platform/acpi/`, `platforms/aarch64-kernel/`, `platforms/aarch64-uefi/`,
  `platforms/uefi-common/demo/smp_demo.cpp`, `platforms/x86_64-uefi/`

## Context
Phase 7 made the libraries multicore-ready (core-local allocation, cross-core channels,
per-core executors), but every image still ran on the boot core. Phase 8 asks for
"multicore startup on both architectures, with one VirtIO queue pair per core". The
architectural rules constrain it: multicore must be additive (a single-core image keeps
no cross-core queues or atomics beyond the interrupt handoff, and pays nothing for code
it does not call), there is no preemptive scheduler, and nothing may depend on hardware
before phase 14, so QEMU (KVM on x86-64, TCG on AArch64) is the test bed.

## Alternatives
- **Execution model.** One executor per core, each core owning its devices' queues and
  its own memory pools, with cross-core work through `sync` channels (chosen: the
  phase-7 design, no shared run queue, no locks on the hot path); or a shared executor
  with work stealing, which needs atomics on every spawn and wake and contradicts the
  pay-for-use rule.
- **Starting cores on x86-64.** The firmware's MP services (EFI_MP_SERVICES_PROTOCOL)
  before ExitBootServices: rejected, EDK2 leaves the cores it started running its own
  code in boot-services memory, which the image may reuse. INIT-SIPI-SIPI from the image
  through a real-mode trampoline (chosen): the trampoline goes real mode, 32-bit
  protected mode, long mode on the boot core's page tables, then calls C++ on the core's
  own stack. It needs a free page below 1 MiB (found in the memory map at boot) and page
  tables below 4 GiB (checked).
- **Starting cores on AArch64.** PSCI CPU_ON (chosen; QEMU virt and every Arm server
  firmware have it) or the spin-table method (older boards; not supported). The core
  starts at EL1 with the MMU off, so its parameters and entry code are cleaned to the
  point of coherency first.
- **Finding the core's own state.** A per-core block at a register the core never
  otherwise uses: IA32_GS_BASE (x86-64, ring 0 only, so no swapgs) and TPIDR_EL1
  (AArch64) (chosen; one load per access). Alternatives: an array indexed by the APIC id
  or MPIDR (a CPUID or MRS on every access, and a sparse id space), or thread-local
  storage (no TLS runtime in the freestanding profile). The boot core's block is set up
  by the ordinary setup, so single-core images use it too, at a cost of one register write
  at boot and one load in the interrupt handler.
- **Stacks and guard pages.** Each started core gets a main stack with an unmapped guard
  page and its own exception stacks. On x86-64 the guard pages are unmapped in the
  identity map before any core starts. On AArch64 that would split a live block mapping
  without break-before-make (the identity map's code does not do it, and the boot core
  may be using memory in the same block), so the stacks are mapped a second time in a
  window (`aarch64::stack_window`, 255 TiB up) where only invalid entries change, each
  with an unmapped page below it.
- **Coroutine frames.** The platform's default frame pools are not shared: a multicore
  image links `uefi-common/src/core_frames.cpp`, whose `vtr_frame_allocate` and
  `vtr_frame_deallocate` replace the runtime's weak single-core ones and pick the running
  core's pools (each started core gets its own pool set and a 1 MiB heap behind it). A
  frame is freed on the core that allocated it, as an executor runs on one core. A lock
  around the shared pools would put an atomic on every frame in single-core images.
- **Interrupts.** x86-64: each core has its own local APIC, so an MSI names the core by
  its APIC id and the per-core sink takes vectors from the same range on every core.
  AArch64 with GICv2m: SPIs are global, so the frame's SPIs are shared out evenly by
  core index at start, each core routing its own (byte writes to GICD_ITARGETSR, so
  cores do not undo each other's); the boot core keeps the first share. GICv2 reaches at
  most eight CPU interfaces, so at most seven cores are started there.
- **VirtIO multiqueue.** VIRTIO_NET_F_MQ with one receive/transmit pair per core
  (chosen): `net_device<T, Dma, MaxPairs>`, the control queue only when `MaxPairs > 1`,
  each pair a `net_queue` (a packet device and event source) started on its own core
  from its own pool, its receive interrupt on its own MSI-X entry. Flow steering is the
  host's: QEMU's multiqueue tap keeps each flow on the queue the guest last sent it from,
  so the image needs no RSS (VIRTIO_NET_F_RSS stays unsupported). The alternative, one
  queue with a dispatcher core forwarding packets over channels, costs a cross-core hop
  per packet.

## Decision
- **1.** `platform::cores()`, `platform::this_core()`, `platform::this_core_id()`,
  `platform::interrupts_taken()` and `platform::start_cores(n, main)` on both UEFI
  platforms; `start_cores` is called once, from the boot core, after the drivers' MMIO
  mappings. Each started core runs `main(index)` with interrupts enabled; it sets its own
  interrupt sink and runs its own executor.
- **2.** At most 16 cores on x86-64 (`platform::max_cores`), 8 on AArch64.
- **3.** No TLB shootdown: page mappings are settled before the first core starts. On x86-64,
  changing a present mapping afterwards (splitting a huge page, unmapping, making a page
  executable or uncached) panics; on AArch64, map_mmio still adds new mappings (invalid
  entries only), which needs none.
- **4.** Single-core profile unchanged apart from the per-core block: `start_cores`, the
  trampoline, the per-core frame allocator and the core start code are in files of their
  own and link only into images that call `start_cores`; the footprint gates of the
  single-core images still pass.
- **5.** What stays boot-core only: PCI configuration through ports 0xcf8/0xcfc on x86-64 (an
  address-then-data pair, not atomic), `map_mmio` and the memory provider (not
  synchronized), `finish`. The serial console is not synchronized: lines printed by
  several cores at once interleave (output only, nothing is corrupted).

## Consequences
- A multicore composition is a set of single-core ones, one per core, plus whatever
  cross-core channels it chooses; nothing in the libraries changes. On the no-OS
  platforms a channel has no doorbell yet: they raise no interrupt on another core (no
  IPI or SGI), so a cross-core wait polls (`mq_echo` checks a shared flag every 20 ms;
  M3 review M3A-6, carried).
- Hardware assumptions recorded, not tested before phase 14/15: the TSC is synchronized
  across cores (KVM keeps it so; the clock reads it on every core); MTRRs and the PAT are
  as the firmware left them on each core (the PAT is copied from the boot core; MTRRs
  are not, as INIT does not reset them); AArch64 caches are coherent across cores in the
  inner shareable domain. TCG on an x86 host cannot show missing barriers, so weak
  ordering waits for the phase-14 Arm hosts.
- A core that does not answer: on x86-64 it is sent INIT again (back to waiting) and
  skipped; on AArch64 a core PSCI refused is skipped, but one PSCI turned on that stays
  silent cannot be stopped, so `start_cores` panics.
- Flows reach their core by hash (the host's queue choice, then `vtr/net/steering.hpp`),
  which spreads them but does not balance them: a core's share of a burst can exceed its
  per-core limits while another core idles. A composition sizes each core for more than
  an even share and makes the over-limit answer graceful (`examples/multiqueue-http`:
  16 HTTP connections per core and 16 lingering 503s, each with a response buffer of its
  own; before 2026-12-12 the 503 was followed by a reset, and `mq_http_uefi_more_pairs`
  failed one run in six).
- Revisit for GICv3 (redistributors per core, the ITS for MSIs: phase 13b), for more
  cores than the static limits, and if a composition needs cores to change page
  mappings at run time (then a shootdown IPI).

## Evidence
- `smp_qemu` (x86-64, KVM, `-smp 4`) and `a64_smp_qemu` (AArch64, TCG one thread per
  vCPU, `-smp 4`), 2026-12-09: every core ran 20 timer sleeps and 20 interrupt handoffs
  on its own executor at the same time, 20 timer and 20 device interrupts each, 203 ms
  (KVM) and 216 ms (TCG) for 200 ms of sleeps. `smp_overflow_qemu` and
  `a64_smp_overflow_qemu`: core 1's stack overflow ends in "stack overflow (core 1
  stack, 256 KiB)", not a reset. Mutations killed: SPIs not routed to their core,
  no guard page in the AArch64 window, every core given index 1.
- `virtio_test`: several pairs negotiated and set through the control queue, refused and
  unanswered commands, per-pair vectors, per-pair receive and transmit, shutdown.
