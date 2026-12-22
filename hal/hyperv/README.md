# hyperv

Status: experimental (0.1.0). Decisions 0200, 0201 and 0202.

Names: target `vtr::hyperv`, include `<vtr/hyperv/...>`, namespace `vtr::hyperv`.

A guest's side of Hyper-V's own interface, on x86-64: finding it, hypercalls, reference
time, the synthetic interrupt controller (SynIC), synthetic timers, VMBus, the bus of its
paravirtual devices, and the network adapter on that bus (NetVSC). QEMU/KVM offers all but
the adapter under its `hv-*` properties and `vmbus-bridge`, where they are tested. Written
from Microsoft's Hypervisor Top-Level Functional Specification (TLFS) and [MS-RNDIS], and
what those do not cover from notes on other implementations; decision 0200 lists what was
read.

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
- `vtr/hyperv/vmbus.hpp`: `vmbus`, one per partition: `connect` and `disconnect`,
  `find_offer` and `wait_offer`, `open` and `close` for channels, `share` and `unshare`
  for other memory a device is given (`release` gives it up without waiting).
- `vtr/hyperv/vmbus_channel.hpp`: `vmbus_channel`, what a device driver uses: `try_send`,
  `try_receive`, `request_space`, and to wait, `readable` and `writable`;
  `vmbus_interrupts`, one per core that owns channels.
- `vtr/hyperv/netvsc.hpp`: `netvsc`, a network adapter as an `io::packet_device`: `start`,
  `stop`, `receive`, `try_transmit`, `poll`, `link_up`, `stats`; `netvsc_storage`, its
  slots.
- `vtr/hyperv/error.hpp`: `error`, the codes of what is thrown;
  `vtr/hyperv/netvsc_error.hpp`: `netvsc_error`, those of the network adapter.

A core's set-up, in this order (`platforms/x86_64-uefi/demo/hyperv_smp_demo.cpp` has it
for several cores):

```cpp
const auto offered = vtr::hyperv::require_hyperv();
vtr::hyperv::reference_clock clock(offered, reference_page); // the boot core, for all
vtr::hyperv::synic synic(offered, message_page, event_page);
vtr::hyperv::idle_source idle(offered, synic);
```

VMBus on top of that, with `bus` and `interrupts` polled by the core's loop beside `idle`
(`platforms/x86_64-uefi/demo/hyperv_vmbus_demo.cpp`; with the channel on another core,
`hyperv_vmbus_smp_demo.cpp` there):

```cpp
synic.enable_source(vtr::hyperv::vmbus_source, vector);
vtr::hyperv::vmbus bus(executor, hypercalls, synic, offer_slots, gpadl_slots);
vtr::hyperv::vmbus_interrupts interrupts(synic);
// in a coroutine:
co_await bus.connect({.vp = vp});
co_await bus.open(channel, *bus.find_offer(device_class), std::move(rings),
                  {.vp = vp, .out_ring_bytes = half});
interrupts.attach(channel);
```

A network adapter opens its channel itself; the loop polls it after `bus` and
`interrupts`:

```cpp
vtr::hyperv::netvsc_storage<> slots;
vtr::hyperv::netvsc nic(executor, bus, interrupts, slots);
co_await nic.start(*bus.find_offer(vtr::hyperv::network_class),
                   {std::move(rings), std::move(receive_buffer), std::move(work)},
                   {.vp = vp, .out_ring_bytes = half});
```

Untrusted input: the host's message slots and reference TSC page, fuzzed by `hyperv_host_fuzz`; its VMBus messages and rings, by `hyperv_vmbus_fuzz`; its NVSP and RNDIS messages, by `hyperv_netvsc_fuzz`
Footprint gate: `hyperv_footprint`

Compliance matrices (`research/protocols/compliance/`): `ms-rndis.md`.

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
- `include/vtr/hyperv/vmbus_message.hpp`, `src/vmbus_message.cpp`: VMBus's channel
  messages as laid out; the decoder of the host's.
- `include/vtr/hyperv/vmbus_ring.hpp`, `src/vmbus_ring.cpp`: the guest's ends of a
  channel's two rings.
- `include/vtr/hyperv/vmbus_channel.hpp`, `src/vmbus_channel.cpp`: an open channel, and a
  core's channel interrupts.
- `include/vtr/hyperv/vmbus.hpp`: the bus; `src/vmbus.cpp`, what callers ask of it;
  `src/vmbus_poll.cpp`, its exchange with the host.
- `include/vtr/hyperv/detail/condition_wait.hpp`: waits for a condition that a poll makes
  true.
- `include/vtr/hyperv/netvsc_message.hpp`, `src/netvsc_message.cpp`: the adapter's
  messages, NVSP and RNDIS: writers, and parsers of the host's.
- `include/vtr/hyperv/netvsc_error.hpp`: the adapter's error codes, in a domain of their
  own, so that an image without it does not link their texts.
- `include/vtr/hyperv/netvsc.hpp`: the adapter; `src/netvsc.cpp`, its start and stop;
  `src/netvsc_data.cpp`, its channel: frames both ways and the host's control messages.
- `tests/hypervisor_model.hpp`: the scripted hypervisor.
- `tests/vmbus_host.hpp`: the simulated VMBus host; `tests/vmbus_fixture.hpp`, a guest on
  it.
- `tests/netvsp_model.hpp`: a virtual switch port on that host;
  `tests/netvsc_fixture.hpp`, the adapter on it.
- `tests/mutations.json`, `tests/vmbus_mutations.json`, `tests/netvsc_mutations.json`: the
  mutations the tests kill.

## Ownership, cancellation, allocation
Nothing is allocated but the coroutine frames of `vmbus`'s operations. Each object that
shares a page with the hypervisor takes it from the caller: identity mapped, 4 KiB aligned
(`page` is), outliving the object, and touched by nothing else meanwhile. Every destructor
turns off what its constructor turned on, except a hypercall page the firmware locked. No
object is copied or moved. `idle_source` keeps a pointer to its `synic`.

`hypercall_page` and `reference_clock` are one per partition, made on the boot core before
other cores start (making a page executable changes a present mapping) and used from any.
`synic` and `idle_source` are one per core, made, used and destroyed on it.

**Memory shared over VMBus** (a channel's rings, or what `share` takes) is a lease the bus
owns from the call until the host has let go of it: it answered the teardown, refused the
memory, answered the unload, or rescinded the channel `rescind_linger` (1 s) ago. `close`
and `unshare` return the lease then. A timeout, a cancellation or a destroyed coroutine
does not shorten that: the bus keeps the lease, finishes the exchange from `poll()`, and
releases it itself. What the host never lets go of is never used again, and
`withheld_pages()` counts it; a successful `disconnect` frees it. A `vmbus` destroyed with
memory still at the host drops those leases unreleased.

`vmbus` keeps offers and shared memory in slots the caller provides, and lives on one
core. A channel belongs to the core of the virtual processor it was opened for: that core
attaches it to its `vmbus_interrupts` once it is open and detaches it before it is closed.
No channel is open, and nothing waits, when a `vmbus` is destroyed. Cancelling an
operation of `vmbus`, or destroying its coroutine, is safe at any moment. An outgoing
packet's bytes are copied during `try_send`; a received packet is in the caller's memory.

**`netvsc`** owns a frame from `try_transmit` until the host completes it, and the three
pieces of memory `start` takes until `stop` returns them. `stop` waits for frames on their
way out for `drain_timeout`; closing the channel gets back the rest, after a rescind once
`rescind_linger` has passed. If the host does not close the channel, `stop` throws, and
those leases are dropped unreleased, as they are when a running `netvsc` is destroyed.
After a `start` that was canceled or threw, `stop` returns the memory too, but for a
receive buffer whose sharing did not succeed: the bus releases that one itself. If the
channel was not opened, all three pieces are released, and `stop` has nothing to do. A
received frame is copied, once, to the caller's lease: its header is copied out and
checked first, so what the host writes to the shared buffer later changes a frame's bytes
at most, never where they are read from. A pending `receive` can be canceled or destroyed
at any moment. It lives on one core, the channel's, and the loop polls it after the bus
and the interrupts.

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
- `vmbus`'s operations throw what `vmbus.hpp` says at each: `io_failure` when the host has
  no VMBus, refuses, cannot be reached or does not answer in time; `protocol_failure` for
  a reply that cannot be used; `state_conflict`, `invalid_argument` and `out_of_space` for
  what the caller asked. The bus stays usable, except after a contact or an unload that
  was not answered. Cancellation is a value: an empty optional or lease, or `false`.
- `vmbus_channel`: a full or empty ring is a value. `state_conflict` (`channel_ended`)
  once the host has withdrawn the channel; `protocol_failure` (`ring_corrupt`) once it
  wrote what cannot be true, after which only `close` is left; `io_failure` if the host
  could not be signaled, with the packet in the ring.
- `netvsc`: `start` and `stop` throw what `netvsc.hpp` says at each: a `netvsc_error` when
  the adapter's side of the host is at fault, an `error` from the bus and the channel.
  After either, `stop` is what is left to call. Once running, what ends the device (a
  rescind, a corrupt ring, a HALT) is thrown by every `receive` and `try_transmit` until
  `stop`, as `io_failure`. Values: a full ring or no free slot, a cancellation, and a
  frame longer than the lease. Its conversion boundaries are where it calls the channel
  from `poll` and `try_transmit`, which remember a throw for the next call, and the close
  in `stop`, which goes on to the next piece of memory.
- Malformed frames and messages, frames beyond the slots and answers to nothing are
  dropped and counted in `netvsc_stats`; the device goes on.
- Host messages about nothing the bus knows, offers beyond the slots, completions nobody
  asked for and packets longer than the caller's memory are dropped and counted
  (`unexpected`, `offers_dropped`, `stray_completions`, `oversized`): the host sends them
  at will.

## Limits and frames
A message carries at most 240 bytes. A wait on the reference page takes at most 16 tries,
then reads the counter register. Times are 100 ns ticks, so a deadline is met at the next
whole tick. `now()` holds for 292 years of partition time.

VMBus: 8190 pages to a piece of shared memory, so just under 32 MiB for a channel's two
rings; channel ids up to 2047; a packet up to 512 KiB, or the ring's data less 16 bytes.
The host has 10 s to answer (`reply_timeout`) and 100 s to unload (`unload_timeout`).
Waits for a packet and for an offer take the caller's deadline, which may be none. The
operations of `vmbus` are coroutines, `open`, `close`, `share` and `unshare` with a second
one inside; sending, receiving, `readable` and `writable` have no frame.

NetVSC: an MTU of 1500 to 9000, lowered to what the host carries; a receive buffer of at
most 15 MiB, of which the host uses about 2 KiB for a frame of 1500 bytes; and, unless
`netvsc_storage` says otherwise, 60 frames being sent, 128 received and not yet taken,
from at most 64 packets. 64 packets to a poll and 64 messages to a range. Each answer has
10 s (`reply_timeout`), and each step of `stop` 1 s (`drain_timeout`). `start` and `stop`
are coroutines over those of `vmbus`; `receive` and `try_transmit` have no frame and
allocate nothing.

## Known hazards
- **An image that uses `idle_source` boots where others panic.** It defines `hal/x86_64`'s
  `vtr_local_apic_fallback`, so it runs without the x2APIC or the TSC-deadline timer, on
  the memory-mapped APIC if it must. It cannot also define an interrupt hook
  (`vtr/x86_64/interrupt_hook.hpp`): both replace the interrupt entry's route, and the
  link fails.
- **The clock and the idle source go together.** A deadline from another clock
  (`tsc_clock`, whose zero is another moment) arms the timer for the wrong time.
- **One connection per interrupt source on KVM.** KVM reports the end of a message to the
  last route made for a SINT, so a host device that puts a message connection and an event
  connection on one source stops sending after its first full slot. Seen with
  `hyperv-testdev`; not with QEMU's VMBus, where `hyperv_vmbus_qemu` looks for it.
- **SINT 1 is the timer's** (`timer_source`) where the hypervisor has no direct timers.
  `idle_source` empties its slot before each wait: an expiry that finds it full raises no
  interrupt. KVM hides that, waking the halted core without one.
- **A host that never answers keeps the memory it was given.** No timeout makes that
  memory safe to use, so the guest is without it until the channel is rescinded or the bus
  unloaded (Ownership, above). Size the slots and pools for a `close` that fails.
- **A rescinded channel's memory comes back after a margin, not on proof.** Hyper-V has
  stopped using it at the rescind and answers nothing more. OpenVMM closes the device just
  after, and no message says when: a device still writing 1 s later would write to memory
  the guest uses again (decision 0201, item 4).
- **A completion's transaction id is the host's word.** The channel checks only that some
  request is outstanding. Look the id up in an `io::op_table`; never index with it.

- **A `netvsc` destroyed without `stop()` loses memory.** The frames being sent and its
  work page are dropped, not released, as the host may still read them.
- **Frames nobody receives hold the host's buffers.** A device that is polled but not read
  keeps up to its slots, then drops what comes.

## Not supported
- Arm64 Hyper-V: discovery, hypercalls and register access differ (decision 0200, item 2).
- A real Hyper-V host has not been tried; what is verified is QEMU/KVM's implementation,
  and VMBus 5.0 and later and the network adapter against the simulated host only, as
  QEMU's bus ends at 4.0 and has no such device.
- Of the network adapter: a send buffer (other guests always offer one), subchannels,
  checksum and segmentation offloads, accelerated networking (a second, passed-through
  adapter), and changing the MTU or address while running. An 802.1Q tag travels beside
  the frame; a tag of type 0x88a8 stays in it, and what a host makes of that is not known.
  Four deviations from [MS-RNDIS] wait for the owner (decision 0202): RESET is never sent,
  no KEEPALIVE is sent (the host's are answered), a QUERY without input has the offset
  Hyper-V wants, and one bad message is dropped without a HALT or RESET.
- Memory whose physical address is not its virtual one: what the host reads is listed by
  address, as in every image here.
- Auto-EOI, polled sources, periodic and lazy timers, timers 1 to 3, the APIC's registers
  as MSRs, extended and rep hypercalls, and the flush and IPI hypercalls.
- VMBus versions before 4.0; monitor pages (every signal is a hypercall); moving an open
  channel to another virtual processor; asking a device for subchannels; the optional
  features of 6.0; confidential VMs; devices with memory-mapped registers, whose address
  space the ACPI node describes.

## Verification
What each test covers is in `tests/README.md`; in short:

- On the scripted hypervisor: `hyperv_test` (19 cases), `hyperv_synic_test` (14 cases).
- VMBus on the simulated host: `hyperv_vmbus_message_test` (6 cases),
  `hyperv_vmbus_ring_test` (19 cases), `hyperv_vmbus_test` (53 cases),
  `hyperv_vmbus_channel_test` (20 cases).
- NetVSC there: `hyperv_netvsc_message_test` (8 cases), `hyperv_netvsc_test` (20 cases,
  the packet-device contract suite among them), `hyperv_netvsc_data_test` (26 cases).
- Fuzzed: `hyperv_host_fuzz`, `hyperv_vmbus_fuzz`, `hyperv_netvsc_fuzz`.
- Booted on QEMU/KVM (`platforms/x86_64-uefi/hyperv.cmake`): every part against QEMU's
  devices, with each CPU feature or property missing, and on several cores.
- `hyperv_footprint_absent`: an image that does not select this links none of it.
- Mutations: `tests/mutations.json`, `tests/vmbus_mutations.json`,
  `tests/netvsc_mutations.json` (`tools/mutate.py --spec`).

## Benchmarks
2026-12-22, AMD Ryzen 9 5950X (32 hardware threads, not pinned), clang 20.1.2 optimized
(linux-clang), at 56cfd6265, with a 1-minute load average of 0.92 to 0.94, fastest of 5
runs. Reproduce with `tools/bench/collect.py --preset linux-clang --runs 5 hyperv_bench`.
They time the guest's own code on the host, against pages in memory: no hypervisor is
involved.

| Benchmark | ns/op |
|---|---|
| hyperv: reference time, valid page | 7.5 |
| hyperv: take a message | 30.2 |
| hyperv: take one event of 2048 | 11.2 |
| vmbus: send 40 bytes | 25.1 |
| vmbus: send 1000 bytes | 34.1 |
| vmbus: receive 40 bytes, one at a time | 29.4 |
| vmbus: receive 40 bytes, of 16 | 10.9 |
| vmbus: receive 1000 bytes, of 8 | 23.9 |
