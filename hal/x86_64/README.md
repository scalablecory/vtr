# x86_64

Status: experimental (0.1.0). Decisions 0018 (platform), 0021 (entropy), 0025 (HAL).

Names: target `vtr::x86_64`, include `<vtr/x86_64/...>`, namespace `vtr::x86_64`.

The x86-64 machine backend: what the no-OS image needs from the CPU once the firmware has
handed the machine over. Split out of `platforms/x86_64-uefi` (decision 0025); the
platform is the composition root that calls it, and keeps its public names
(`platform::tsc_clock` is `x86_64::tsc_clock`). [USAGE.md](USAGE.md) shows it in use.

- CPU setup: GDT, TSS, IDT, identity paging, the main stack's guard;
- the x2APIC with the TSC-deadline timer, MSI delivery and self-IPIs;
- the TSC clock and its calibration, and the idle source;
- MMIO and DMA mappings, PCI configuration through ports or ECAM;
- RDSEED/RDRAND entropy and the crypto library's CPU features;
- the COM1 serial console;
- starting the other cores (decision 0037).

The freestanding build compiles all of it. A hosted build on an x86-64 machine compiles
only what runs unprivileged (CPUID, RDSEED, RDRAND) and the arithmetic, for the host
tests. The example, `examples/x86_64_strobe.cpp`, is booted by `guides_qemu`.

## Files

- `include/vtr/x86_64/x86_64.hpp`: `setup_cpu` (GDT, TSS with three IST stacks, IDT,
  identity paging with no-execute data and read-only rodata, x2APIC with the TSC-deadline
  timer), `map_ram` (RAM beside the devices below 4 GiB), `allow_execute`, the main stack
  and its guard; the TSC clock and calibration
  (`reported_tsc_hz`: CPUID leaf 0x15, else KVM's pvclock parameters, MSR `0x4b564d01`,
  read once and released, else Hyper-V's frequency register; `calibrate_tsc(stall)` times
  a firmware delay otherwise); `kvm_features`; the interrupt sink, MSI messages and
  self-IPIs (`apic_lines`), the idle source; `map_mmio`, `identity_dma`, `uncached_mmio`
  (whole 2 MiB pages of a range inside a write-back GiB are made uncached as they are, so
  a 256 MiB ECAM window takes one page directory); PCI configuration through ports
  (`port_config_access`: the first 256 bytes, all ones past them) and through an ECAM
  window with ports for other buses (`pci_config_access`, which the platform fills from
  the MCFG); RDSEED/RDRAND (`x86_rng`, `cpu_entropy`); `crypto_features()`
  (`crypto_features.hpp`: AES-NI, and PCLMULQDQ with SSSE3, from CPUID, for
  `crypto::cpu_features`; unprivileged, so Linux processes on x86-64 use it too); the COM1
  console (`print`, `format`, `serial_console`, and `write_some`, a FIFO's worth when it
  is empty, for a writer that must not wait). The machine services also satisfy the
  `machine` concepts (`dma_domain`, `mmio_mapper`, `interrupt_lines`, `console`).
- `include/vtr/x86_64/cpu.hpp`: instruction wrappers (port I/O, MSRs, CPUID, `cli`/`sti`).
- `include/vtr/x86_64/vectors.hpp`: interrupt vectors and the stub frame, shared with
  `src/isr.cpp` (compiled with `-mgeneral-regs-only`, so it includes no libstdc++ header).
- `include/vtr/x86_64/interrupt_hook.hpp`: `VTR_X86_64_INTERRUPT_HOOK(vector, fn)`, an
  image's own `noexcept` code run on one IDT vector before the HAL's handling, for device
  tests and latency measurement. The stubs call `vtr_isr_route`, a weak alias of the
  dispatch that the macro replaces, so an image without a hook is unchanged; the route
  saves the x87 and SSE state around the hook (FXSAVE64).
- `include/vtr/x86_64/hypervisor.hpp`: `find_hypervisor_leaves`, the search for a
  hypervisor's CPUID leaves by signature (QEMU moves KVM's from 0x40000000 to 0x40000100
  when it also presents Hyper-V's), the Hyper-V leaves the TSC frequency needs, and
  `hyperv_apic_msrs`, whether Hyper-V recommends its MSRs for the APIC.
- `include/vtr/x86_64/local_apic.hpp`: booting without the x2APIC or the TSC-deadline
  timer, for an image with another timer (`hal/hyperv`): `vtr_local_apic_fallback`, a weak
  function that panics by default, and `setup_local_apic_without_timer`.
- `include/vtr/x86_64/tsc_math.hpp`: tick and nanosecond conversions, and the tick a timer
  deadline is armed for. The idle source checks, with interrupts off, whether the one-shot
  timer already fired by comparing the TSC with the tick its register holds (0 once the
  interrupt was taken). A soak run found the earlier version idling 100 s past a 20 ms
  timer: the tick multiplier was 1e-6 short, so deadlines fired early by an amount growing
  with uptime, and an early fire just before `cli` was mistaken for "not yet".
- `include/vtr/x86_64/deadline.hpp`: `arm_by` and `shot_spent`, when an idle source writes
  its timer's register, a VM exit in a guest: only for a deadline earlier than the tick
  still armed. A deadline that moved later therefore wakes the core once too early, and
  never late.
- `include/vtr/x86_64/crypto_features.hpp`: `crypto_features()`, the CPUID bits the
  crypto library's providers use.
- `src/machine.cpp`: `setup_cpu` and the machine services after ExitBootServices: GDT,
  IDT, paging and MMIO mappings, the x2APIC and its timer, the TSC clock and calibration,
  the idle source, PCI configuration.
- `src/core_setup.hpp`: internal; the per-core GDT, TSS and IDT setup shared by
  `machine.cpp` (the boot core) and `smp.cpp` (the others).
- `src/isr.cpp`: the interrupt and exception entry stubs, compiled with
  `-mgeneral-regs-only`; `src/isr_dispatch.hpp`: what they do with an interrupt, over the
  way it is ended.
- `src/interrupted_frames.cpp`: the stub's unwind table, through which a backtrace goes on
  into the interrupted code; linked only by an image that asks (decision 0257 item 13).
- `src/xapic.cpp`, `src/isr_xapic.cpp`, `src/xapic.hpp`: the memory-mapped local APIC, and
  the interrupt entry and IPIs that work with either APIC; linked only by an image that
  calls `setup_local_apic_without_timer`. Where Hyper-V recommends its two MSRs for a
  memory-mapped APIC, an interrupt is sent and ended with one register write each (the
  boot says so).
- `src/smp.cpp`: `start_cores`: INIT-SIPI-SIPI and the real-mode trampoline to long mode;
  linked only by an image that calls it.
- `src/entropy.cpp`: RDSEED and RDRAND with the feature probe; also built for the host
  tests.
- `src/console.cpp`: the COM1 serial console over `vtr/core/printf.hpp` and
  `machine::serial_line`, which decides what it does when the port takes nothing.
- `src/unwind_registers.cpp`: `vtr_unwind_capture` and `vtr_unwind_restore`, the
  register save and restore of the `unwind` library (decision 0096 item 2); also built
  for the host, where `x86_64_unwind_frames_test` walks the test binary's own frames.

Untrusted input: none (CPU state; the firmware's memory map is validated by `uefi`).
Footprint gate: `m1_footprint_uefi`.

## Ownership, interrupts, allocation

After `setup_cpu` this owns the GDT, IDT and identity page tables, the x2APIC and its
timer, and the serial port. Page tables come from a fixed pool of 32 in `.bss`; `map_mmio`
maps a range uncached: a GiB page of its own where nothing is mapped, or uncached 4 KiB
pages inside memory already mapped write-back (the low GiBs, where OVMF's 32-bit PCI
window starts), so MMIO does not rely on the firmware's MTRRs.

From 3 to 4 GiB a PC has its devices, and some machines have RAM beside them (Hyper-V up
to about 3.9 GiB). That GiB is uncached from the start, and `map_ram` makes write-back
what the composition says is RAM: whole 2 MiB pages as they are, and 4 KiB pages where RAM
ends inside one, so no device lies under a write-back page. These splits stop when half of
the pool is taken; RAM in further such pages stays uncached: correct, and some fifty to a
hundred times slower. `map_ram` returns how many pages that are, and `x86_64-uefi` prints
it; ranges that meet are to be joined first (`uefi::each_ram_range`), as each edge can
take a table. Above 4 GiB each GiB up to the end of RAM is write-back whole, holes
included, and a device there is uncached from its `map_mmio` on; in a GiB past RAM it is
uncached whole.

`map_write_combining` (a
framebuffer) sets PAT entry 4 to write-combining once, splits the range's GiBs into 2 MiB
pages and selects entry 4 on each page of the range; it returns nullptr for an empty,
wrapping or out-of-reach range or one whose tables would not fit the pool, and must run
before other cores start (they copy the boot core's PAT). The 4 KiB split of a later
`map_mmio` inside such a 2 MiB page does not carry the PAT bit: that page becomes
write-back under the MTRRs (slower, never wrong). `page_write_combining` reports a page's
type. Exhausting the pool panics. RAM is mapped up to `max_mapped_ram` (8 TiB) and no
further (the composition gives out no memory above it); a map describing RAM up to 2^64 no
longer wraps the count of GiBs to map. DMA is identity mapped and assumed cache-coherent
(`identity_dma`, a `machine::linear_dma_domain` over `identity_memory`, decision 0039;
true for x86-64 with virtio under QEMU; recorded for the hardware phases). MMIO is mapped
by `phys_addr`. Interrupt handlers do no work beyond acknowledging and marking an
`interrupt_source`; the idle source wakes the executor, which runs the handoff in task
context. An image's interrupt hook (`interrupt_hook.hpp`) runs before that, on the
interrupted stack with interrupts masked. Nothing allocates.

The image runs on `main_stack_bytes` (256 KiB) in `.bss`, with an unmapped 4 KiB guard
page below it. An overflow faults on the guard, and pushing that fault's frame faults
again; the double fault runs on its own stack (IST 1), and the report says
`vtr: stack overflow`. NMI and machine check also have their own 16 KiB stacks (IST 2 and
3); those stacks have no guard pages. Page permissions: the identity map is 1 GiB pages,
read-write and no-execute (EFER.NXE), except the image's text (read-execute) and rodata
(read-only, CR0.WP set), mapped in 4 KiB pages from the `image_layout` the composition
passes, and code `allow_execute` names. The null page and the stack guard are not mapped.
An exception prints the vector, registers and, for a page fault, its kind (`null pointer
dereference`, `write to a read-only page`, `execution of a no-execute page`, `stack
overflow`), then panics through the composition's `vtr_panic_handler`.

## Known hazards

- The IST stacks have no guard pages: an NMI or machine-check handler that overflows
  corrupts `.bss` silently. The handlers only print and panic; an interrupt hook on one
  of those vectors runs on that stack too.
- A console that nobody empties loses text. `print` and `write` wait for a port that takes
  nothing once, 50 to 300 ms (by the CPU's frequency), and then drop text at one look at
  the port each, until it takes some again; a line then says how many characters were
  lost. A panic waits once more. Nothing is lost on a UART that sends at 115,200 baud. A
  far end that takes a little now and then holds the core for each text, for that wait and
  a 64th of it for each character sent: at 3 GHz up to 6.5 s for 4 KB.
- An interrupt hook's route saves the x87 and SSE state only: a hook built with AVX
  would corrupt the interrupted code's upper vector halves. The images target the
  baseline x86-64 instruction set, which has none.
- `calibrate_tsc` without CPUID leaf 0x15 or KVM's clock relies on the firmware's `Stall`
  accuracy, and ignores a failing `Stall`'s status (phase 8's carried list, with: a
  hypervisor-published kvmclock shift of 64 or more, `%h`/`%j` unsupported by the
  formatter, `map_mmio` panicking where the `mmio_mapper` concept says nullptr, a
  zero-length MMIO map).
- A core whose APIC id is over 255 starts only where the hypervisor offers KVM's extended
  destination ids, as no MSI could name it otherwise; elsewhere its start panics. QEMU has
  them with `kernel-irqchip=split` alone. Hyper-V's own way is not used.
- Several cores (decision 0037): no TLB shootdown. Once `start_cores` has run, changing a
  present mapping (splitting a huge page, unmapping, `allow_execute`, uncached MMIO pages
  inside an existing mapping) panics; `map_mmio` of new ranges still works. PCI
  configuration through ports 0xcf8/0xcfc (an address write, then a data access) and
  `map_mmio` are not synchronized: call them
  from the boot core before starting the others. Assumed, untested before phase 14: the
  TSC is synchronized across cores and the firmware left every core's MTRRs alike.

### Several cores

`start_cores(trampoline, specs, count, entry, arg)` starts the cores named by APIC id
with INIT-SIPI-SIPI through a real-mode trampoline copied to `trampoline` (a free page
below 1 MiB; the page tables must be below 4 GiB). Each runs `entry(index, arg)` with
interrupts enabled on its own guarded main stack (in the `core_memory_bytes` the caller
gives it), with its own GDT, TSS, IST stacks and local APIC; the IDT is shared. A core
that does not answer within 100 ms is sent INIT again and skipped. The core's own state
(interrupt counts, sink, MSI target) is a block at IA32_GS_BASE, set on the boot core by
`setup` too, so single-core images use the same paths; the start code itself links only
into images that call `start_cores`. `interrupt_apic(apic_id, line)` raises a line on
another core (a fixed IPI to the line's vector, after a fence): the cross-core doorbell,
which `platform::interrupt_core` addresses by index (`smp_doorbell_qemu`: 2000 round
trips between two cores with no timer armed).

## Not supported

More than 16 cores (`platform::max_cores`), CPU hot-plug, a core stopping, a CPU without
the x2APIC or the TSC-deadline timer unless the image has another timer source
(`local_apic.hpp`; setup panics by name), an xAPIC moved from 0xfee00000, a TSC that is
not invariant (the platform warns; time may drift), an IOMMU, non-coherent DMA, legacy PIC
or IO-APIC routing (the PICs are masked; devices use MSI), PCI segments other than 0 (the
MCFG's other windows), power management.

## Verification

- Host tests: `tsc_math_test` (tick and nanosecond conversions and deadline ticks over a
  day of uptime at several frequencies), `x86_64_deadline_test` (8 cases: when the timer's
  register is written, over one that records it, with shots taken before and after each
  write and early), `x86_64_hypervisor_test` (the leaf search on a scripted CPUID, the
  bounds on a published frequency, when Hyper-V's MSRs are used for the APIC),
  `x86_64_entropy_test` (this CPU's RDSEED/RDRAND through the shared entropy contract),
  `x86_64_crypto_features_test` (the CPUID bit mapping; this host's probe against
  `__builtin_cpu_supports`, selecting AES-NI), `x86_64_page_tables_test` (4 cases: the
  entries for 3 to 4 GiB against a plain list of the RAM, over 200 random layouts; the
  tables that run out; devices mapped late).
- Booted through `platforms/x86_64-uefi` (`kvm-x86_64` preset): `tick_demo_qemu` (timer,
  self-IPI handoff, a deadline that moves later, then nearer, a wake with no timer due, a
  shot delivered early, deadlines already past), `entropy_contract_qemu`,
  `fault_demo_qemu`, `stack_overflow_qemu`, `null_deref_qemu`, `write_text_qemu`,
  `exec_data_qemu`, `mmio_qemu`, `memory_qemu`, and the M1 acceptance test `m1_uefi`;
  several cores: `smp_qemu` (four cores, each 20 timer sleeps and 20 interrupt handoffs on
  its own executor), `smp_overflow_qemu` (core 1's guard page), `mq_echo_uefi` (one
  virtio-net queue pair per core), and a device's MSI on each of four cores with APIC ids
  0 to 3 (`msi_cores_qemu`), with ids up to 771 (`msi_far_cores_qemu`,
  `msi_far_cores_hv_qemu`), and where no MSI can name such a core
  (`msi_far_cores_refused_qemu`). The interrupt hook: `interrupt_hook_qemu` and
  `interrupt_hook_throw_qemu` (`tests/freestanding/interrupt_hook.cpp`, the same on every
  no-OS HAL). `write_some` under a serial reader that stops: `hello_web_serial_stall_qemu`
  (`examples/hello-web`); `write`, `print` and a panic under one: `console_stall_qemu`
  (the line itself on a modelled UART: `machine_serial_line_test` in
  `libraries/platform/machine`). A missing x2APIC or TSC-deadline timer: `no_x2apic_qemu`
  and `no_tsc_deadline_qemu` (the panics); the memory-mapped APIC, and the leaves behind
  Hyper-V's: `hal/hyperv`'s booted tests; the APIC set up again in the other mode:
  `setup_x2apic_qemu`, and refused: `setup_xapic_qemu`.
- The mutation specs are in `tests/mutations.json`, and the one recorded without a
  spec in `tests/README.md`.

## Benchmarks

2026-12-08, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads), clang 20 optimized
(linux-clang), pinned to CPU 2, median of 5 runs, load average about 3.3
(`tsc_math_bench`):

| Benchmark | ns/op |
|---|---|
| TSC ticks to nanoseconds | 0.73 |
| deadline to TSC tick | 3.72 |

The compiler knew the inputs of those. With them hidden (`bench::hide`), as in an image,
which learns its scale at boot (2026-12-23, AMD Ryzen 9 5950X under WSL2, clang 20
optimized, pinned to CPU 8, median of 5 runs, three times, load average 0.3 to 0.5):

| Benchmark | ns/op | instructions | instructions with the inputs known |
|---|---|---|---|
| TSC ticks to nanoseconds | 1.07 | 12 | 6 |
| deadline to TSC tick | 3.73 | 61 | 127 |

What one request costs the web app's image in VM exits, with the timer's register written
at every idle and as it is now (2026-12-23, AMD Ryzen 9 5950X, KVM nested under Hyper-V,
`wrk` for 5 s, five rounds, KVM's counters from QEMU's `info stats vcpu`):

| Connections | Exits a request, before | now | Halts a request |
|---|---|---|---|
| 1 | 4.02 | 3.02 | 1.00 |
| 24 | 0.30 | 0.26 | 0.05 |

The write takes 3.01 to 3.17 us in that guest (`runtime_bench`, `platforms/x86_64-uefi`;
three boots), a CPUID 3.28 to 3.48. A KVM that is not nested was not measured.

There was no gain in requests a second or latency: the write comes after the answer has
left. On the quiet machine, medians of five rounds in turn:

| | 1 connection, before | now | 24 connections, before | now |
|---|---|---|---|---|
| Requests a second | 12,351 | 12,345 | 187,254 | 189,266 |
| p50 latency, us | 76 | 76 | 112 | 111 |

There is less core time for each request at part load, 13% with 1 connection and 9% with
24. Three rounds in turn at a load average of 2 to 3 on the same nested KVM, median and
range, in us:

| Connections | before | now |
|---|---|---|
| 1 | 27.8 (27.4 to 28.1) | 24.3 (23.7 to 24.5) |
| 24 | 2.66 (2.61 to 2.78) | 2.42 (2.39 to 2.46) |

It is the CPU time of QEMU's vCPU thread (`/proc/PID/task/TID/schedstat`) less the time
KVM polled for a wakeup while the guest was halted (the two halt-poll times of
`info stats vcpu`, for polls that saw a wakeup and polls that did not), divided by the
requests. A core that never goes idle hardly writes the timer, so nothing is expected at
its limit; that was not measured.
