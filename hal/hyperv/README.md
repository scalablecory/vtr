# hyperv

Status: experimental (0.1.0). Decision 0200.

Names: target `vtr::hyperv`, include `<vtr/hyperv/...>`, namespace `vtr::hyperv`.

A guest's side of Hyper-V's own interface, on x86-64: finding it, hypercalls, reference
time, the synthetic interrupt controller (SynIC) and synthetic timers. Also what QEMU/KVM
offers under its `hv-*` properties, where it is tested. Written from Microsoft's
Hypervisor Top-Level Functional Specification (TLFS); decision 0200 lists what was read.
VMBus and its devices are not here yet.

API:
- `vtr/hyperv/features.hpp`: `discover()` finds the interface by its signature and gives
  the partition's `features` (empty elsewhere), `require_hyperv()` throws instead;
  `features::has` and `features::require` ask for a `privilege`.
- `vtr/hyperv/hypercall.hpp`: `hypercall_page` enables the page and calls through it;
  `post_message(port, connection, type, payload)` and `signal_event(port, connection,
  flag)` over any `hypercall_port`.
- `vtr/hyperv/reference_time.hpp`: `reference_clock`, a `time::clock` over the reference
  TSC page, one per partition; `reference_ticks`, its arithmetic.
- `vtr/hyperv/synic.hpp`: `synic`, one per virtual processor: `enable_source`,
  `mask_source`, `take(source)` for messages, `take_events(source, each)` for event flags;
  `decode_message`; `vp_index`.
- `vtr/hyperv/timer.hpp`: `idle_source`, the blocking event source of an executor whose
  clock is `reference_clock`; `one_shot_timer` and `timer_count` under it.
- `vtr/hyperv/error.hpp`: `error`, the domain of what is thrown.

A core's set-up, in this order (`platforms/x86_64-uefi/demo/hyperv_smp_demo.cpp` has it
for several cores):

```cpp
const auto offered = vtr::hyperv::require_hyperv();
vtr::hyperv::reference_clock clock(offered, reference_page); // the boot core, for all
vtr::hyperv::synic synic(offered, message_page, event_page);
vtr::hyperv::idle_source idle(offered, synic);
```

Untrusted input: the host's message slots and reference TSC page, fuzzed by `hyperv_host_fuzz`
Footprint gate: `hyperv_footprint`

## Files
- `include/vtr/hyperv/error.hpp`: the error codes, their domain and descriptions.
- `include/vtr/hyperv/access.hpp`: the registers, the shared `page`, and
  `partition_access`, through which every part reaches the hypervisor (`msr_access` in a
  guest, a model in the tests).
- `include/vtr/hyperv/features.hpp`: discovery and privileges.
- `include/vtr/hyperv/hypercall.hpp`: the hypercall page and the two calls.
- `include/vtr/hyperv/reference_time.hpp`: the clock.
- `include/vtr/hyperv/synic.hpp`, `src/synic.cpp`: the SynIC; the message decoder.
- `include/vtr/hyperv/timer.hpp`, `src/timer.cpp`: the timer; the idle wait and the boot
  without the x2APIC or the TSC-deadline timer (images only).
- `tests/hypervisor_model.hpp`: the scripted hypervisor.
- `tests/mutations.json`: the mutations the tests kill.

## Ownership, cancellation, allocation
Nothing is allocated. Each object that shares a page with the hypervisor takes it from the
caller: identity mapped, 4 KiB aligned (`page` is), outliving the object, and touched by
nothing else meanwhile. Every destructor turns off what its constructor turned on, except a
hypercall page the firmware locked. No object is copied or moved. `idle_source` keeps a
pointer to its `synic`. There are no coroutines and nothing to cancel.

`hypercall_page` and `reference_clock` are one per partition, made on the boot core before
other cores start (making a page executable changes a present mapping) and used from any.
`synic` and `idle_source` are one per core, made, used and destroyed on it.

### Errors
- Every constructor, `require`, `require_hyperv` and `vp_index`: `invalid_argument`
  (`unsupported`) with the `error` that names what the hypervisor lacks, before any
  register is written.
- `hypercall_page`: also `io_failure` (`hypercall_page_refused`) when the page does not
  read back enabled.
- `post_message`: `false` when the host has no buffer (exhaustion: try again after a
  pause); `invalid_argument` (`bad_message`) for a type or size that cannot be posted,
  before the call; `io_failure` with the hypervisor's status otherwise. `signal_event`:
  `io_failure`.
- A malformed message from the host is a value, as the host sends them at will: `take`
  drops it and counts it in `malformed()`.

## Limits and frames
A message carries at most 240 bytes. A wait on the reference page takes at most 16 tries,
then reads the counter register. Times are 100 ns ticks, so a deadline is met at the next
whole tick. `now()` holds for 292 years of partition time. No coroutines, so no frames.

## Known hazards
- **An image that uses `idle_source` boots where others panic.** It defines `hal/x86_64`'s
  `vtr_local_apic_fallback`, so it runs without the x2APIC or the TSC-deadline timer, on the
  memory-mapped APIC if it must. It cannot also define an interrupt hook
  (`vtr/x86_64/interrupt_hook.hpp`): both replace the interrupt entry's route, and the
  link fails.
- **The clock and the idle source go together.** A deadline from another clock
  (`tsc_clock`, whose zero is another moment) arms the timer for the wrong time.
- **One connection per interrupt source on KVM.** KVM reports the end of a message to the
  last route made for a SINT, so a host device that puts a message connection and an event
  connection on one source stops sending after its first full slot. Seen with
  `hyperv-testdev`.
- **SINT 1 is the timer's** (`timer_source`) where the hypervisor has no direct timers.
  `idle_source` empties its slot before each wait: an expiry that finds it full raises no
  interrupt. KVM hides that, waking the halted core without one.

## Not supported
- Arm64 Hyper-V: discovery, hypercalls and register access differ (decision 0200, item 2).
- A real Hyper-V host has not been tried; what is verified is QEMU/KVM's implementation.
- Auto-EOI, polled sources, periodic and lazy timers, timers 1 to 3, the APIC's registers
  as MSRs, extended and rep hypercalls, and the flush and IPI hypercalls.

## Verification
- `hyperv_test` (19 cases): discovery and each privilege, on scripted CPUID leaves; the
  hypercall page (enabled, locked by firmware, refused); message and event layouts, and
  every status; the reference time's arithmetic, sequence 0, a change during the read and
  a page that never settles.
- `hyperv_synic_test` (14 cases): the SynIC's start, end and reserved bits; messages, the
  pending flag and end of message; impossible sizes; event flags; timer counts, direct and
  by message.
- `hyperv_host_fuzz`: any message slot and reference page.
- Booted on QEMU/KVM (`platforms/x86_64-uefi/hyperv.cmake`): `hyperv_direct_qemu` and
  `hyperv_message_qemu` (timers by vector and by message) run every part against
  `hyperv-testdev`; `hyperv_no_apic_features_qemu` and its variants the same without the
  x2APIC, the TSC-deadline timer or both; `hyperv_no_kvm_leaves_qemu` without KVM's own
  leaves; `hyperv_smp_qemu` and its variants on four cores; `hyperv_absent_qemu` and the
  `hyperv_without_*` tests refuse, by name, a guest with a property missing;
  `hyperv_no_timer_qemu` panics by name.
- `hyperv_footprint_absent`: an image that does not select this links none of it.
- Mutations: `tests/mutations.json` (`tools/mutate.py --spec`).

## Benchmarks
2026-12-22, AMD Ryzen 9 5950X (32 hardware threads, not pinned), clang 20.1.2 optimized
(linux-clang), under the measurement lock at a 1-minute load average of 0.95 to 0.96,
fastest of 5 runs. Reproduce with `tools/bench/collect.py --runs 5 hyperv_bench`. They time
the guest's own code on the host, against pages in memory: no hypervisor is involved.

| Benchmark | ns/op |
|---|---|
| reference time, valid page | 7.7 |
| take a message | 30.9 |
| take one event of 2048 | 11.9 |
