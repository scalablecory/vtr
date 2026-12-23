# hyperv

Status: experimental (0.1.0). Decisions 0200 to 0203 and 0209.

Names: target `vtr::hyperv`, include `<vtr/hyperv/...>`, namespace `vtr::hyperv`.

A guest's side of Hyper-V's own interface, on x86-64: finding it, hypercalls, reference
time, the synthetic interrupt controller (SynIC), synthetic timers, VMBus, the bus of its
paravirtual devices, and on that bus the network adapter (NetVSC) and the SCSI controller
with its disks (StorVSC). QEMU/KVM offers all but those two devices under its `hv-*`
properties and `vmbus-bridge`, where they are tested. Written from Microsoft's Hypervisor
Top-Level Functional Specification (TLFS) and [MS-RNDIS], and what those do not cover from
notes on other implementations; decision 0200 lists what was read.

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
  `stop`, `receive`, `try_transmit`, `poll`, `link_up`, `stats`; `netvsc_slots`, how many
  frames it keeps track of, and `netvsc_slots::most`, as many as its memory can need.
- `vtr/hyperv/storvsc.hpp`: `storvsc`, a SCSI controller: `start`, `stop`, `find_disks`,
  `poll`, `stats`; `storvsc_disk`, a disk behind it as an `io::block_device`: `open`,
  `read_blocks`, `write_blocks`, `flush`, `changed`, `last_failure`.
- `vtr/hyperv/time_sync.hpp`: `read_host_time`, the host's UTC time, asked for once, in
  the place of a real-time clock; `answer_time_sync`, the service's messages.
- `vtr/hyperv/error.hpp`: `error`, the codes of what is thrown;
  `vtr/hyperv/netvsc_error.hpp` and `vtr/hyperv/storvsc_error.hpp`: `netvsc_error` and
  `storvsc_error`, those of the two devices.

A core's set-up, in this order (`platforms/x86_64-uefi/demo/hyperv_smp_demo.cpp` has it
for several cores):

```cpp
const auto offered = vtr::hyperv::require_hyperv();
vtr::hyperv::reference_clock clock(offered, reference_page); // the boot core, for all
vtr::hyperv::synic synic(offered, message_page, event_page);
vtr::hyperv::idle_source idle(offered, clock, synic);
```

VMBus on top of that, with `bus` and `interrupts` polled by the core's loop beside `idle`
(`platforms/x86_64-uefi/demo/hyperv_vmbus_demo.cpp`; with the channel on another core,
`hyperv_vmbus_smp_demo.cpp` there):

```cpp
synic.enable_source(vtr::hyperv::vmbus_source, vector);
vtr::hyperv::vmbus bus(executor, hypercalls, synic, {}, {}, page_source); // or slots of yours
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
const auto slots = vtr::hyperv::netvsc_slots::most(half, receive_buffer.capacity());
// `work` has slots.work_bytes(), `records` slots.record_bytes()
vtr::hyperv::netvsc nic(executor, bus, interrupts);
co_await nic.start(*bus.find_offer(vtr::hyperv::network_class),
                   {std::move(rings), std::move(receive_buffer), std::move(work),
                    std::move(records)},
                   {.vp = vp, .out_ring_bytes = half, .slots = slots});
```

A SCSI controller is started the same way, and then each of its disks is opened
(`find_disks` lists the units of a target; other guests look at targets 0 and 1):

```cpp
vtr::hyperv::storvsc controller(executor, bus, interrupts);
vtr::hyperv::storvsc_disk disk(controller, {.lun = 0});
co_await controller.start(*bus.find_offer(vtr::hyperv::scsi_class), std::move(rings),
                          {.vp = vp, .out_ring_bytes = half});
co_await disk.open(std::move(scratch)); // now an io::block_device
```

Untrusted input: the host's message slots and reference TSC page, fuzzed by `hyperv_host_fuzz`; its VMBus messages and rings, by `hyperv_vmbus_fuzz`; its NVSP and RNDIS messages, by `hyperv_netvsc_fuzz`; its storage packets, SCSI results and disks' answers, by `hyperv_storvsc_fuzz`; its time messages, by `hyperv_time_sync_fuzz`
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
- `include/vtr/hyperv/detail/slot_table.hpp`: the bus's slots, and the pages of more.
- `include/vtr/hyperv/netvsc_message.hpp`, `src/netvsc_message.cpp`: the adapter's
  messages, NVSP and RNDIS: writers, and parsers of the host's.
- `include/vtr/hyperv/netvsc_error.hpp`: the adapter's error codes, in a domain of their
  own, so that an image without it does not link their texts.
- `include/vtr/hyperv/netvsc.hpp`: the adapter; `src/netvsc.cpp`, its start and stop;
  `src/netvsc_data.cpp`, its channel: frames both ways and the host's control messages.
- `include/vtr/hyperv/storvsc_message.hpp`, `src/storvsc_message.cpp`: the SCSI
  controller's packets, the SCSI commands a disk needs, and what their results mean.
- `include/vtr/hyperv/storvsc_error.hpp`: the controller's error codes, a domain too.
- `include/vtr/hyperv/storvsc.hpp`: the controller and its disks; `src/storvsc.cpp`,
  start, stop and the questions about a disk; `src/storvsc_data.cpp`, the channel:
  requests out, results in, and what a failure does.
- `include/vtr/hyperv/time_sync.hpp`, `src/time_sync.cpp`: the time synchronization
  service, its messages and one reading of it;
  `include/vtr/hyperv/testing/time_sync_model.hpp`, that service on the simulated host.
- `include/vtr/hyperv/testing/hypervisor_model.hpp`: the scripted hypervisor, for hosted
  tests, as are the next four.
- `include/vtr/hyperv/testing/dynamic_memory.hpp`: the guest's side of the Dynamic Memory
  handshake, for a test or a demo to say on a channel, to QEMU or to Hyper-V.
- `include/vtr/hyperv/testing/vmbus_host.hpp`: the simulated VMBus host;
  `tests/vmbus_fixture.hpp`, a guest on it.
- `include/vtr/hyperv/testing/netvsp_model.hpp`: a virtual switch port on that host;
  `tests/netvsc_fixture.hpp`, the adapter on it.
- `include/vtr/hyperv/testing/storvsp_model.hpp`: a SCSI controller with disks on that
  host; `tests/storvsc_fixture.hpp`, the driver on it.
- `include/vtr/hyperv/testing/blank_disk.hpp`: whether a disk of a test's own machine
  looks empty, before a demo writes to it. No proof: it reads the first MiB and the last
  64 KiB.
- `include/vtr/hyperv/testing/detail/vmbus_host_impl.hpp`,
  `include/vtr/hyperv/testing/detail/netvsp_model_impl.hpp`,
  `include/vtr/hyperv/testing/detail/storvsp_model_impl.hpp`: the longer bodies of
  the simulated host, the port and the controller.
- `tests/mutations.json`, `tests/vmbus_mutations.json`, `tests/netvsc_mutations.json`,
  `tests/storvsc_mutations.json`, `tests/time_sync_mutations.json`: the mutations the
  tests kill.

## Ownership, cancellation, allocation
Nothing is allocated but the coroutine frames of `vmbus`'s operations. Each object that
shares a page with the hypervisor takes it from the caller: identity mapped, 4 KiB aligned
(`page` is), outliving the object, and touched by nothing else meanwhile. Every destructor
turns off what its constructor turned on, except a hypercall page the firmware locked. No
object is copied or moved. `idle_source` keeps pointers to its `reference_clock` and
its `synic`.

`hypercall_page` and `reference_clock` are one per partition, made on the boot core before
other cores start (making a page executable changes a present mapping) and used from any.
`synic` and `idle_source` are one per core, made, used and destroyed on it.

**Memory shared over VMBus** (a channel's rings, or what `share` takes) is a lease the bus
owns from the call until the host has let go of it: it answered the teardown, refused the
memory, or answered the unload. After a rescind the teardown is posted all the same, and
its answer counts once `rescind_linger` (1 s) has passed. `close` and `unshare` return the
lease then. A timeout, a cancellation or a destroyed coroutine does not shorten that: the
bus keeps the lease, finishes the exchange from `poll()`, and releases it itself. What the
host never lets go of is never used again, and `withheld_pages()` counts it; a successful
`disconnect` frees it. A `vmbus` destroyed with memory still at the host drops those
leases unreleased, so what they came from must live as long as the program.

`vmbus` keeps offers and shared memory in slots: those the caller provides, then pages of
more from the source it was given, which go back when the bus is destroyed. It lives on one
core. A channel belongs to the core of the virtual processor it was opened for: that core
attaches it to its `vmbus_interrupts` once it is open and detaches it before it is closed.
No channel is open, and nothing waits, when a `vmbus` is destroyed. Cancelling an
operation of `vmbus`, or destroying its coroutine, is safe at any moment. An outgoing
packet's bytes are copied during `try_send`; a received packet is in the caller's memory.

**`netvsc`** owns a frame from `try_transmit` until the host completes it, and the three
pieces of memory `start` takes until `stop` returns them. `stop` waits for frames on their
way out for `drain_timeout`; closing the channel gets back the rest, after a rescind once
`rescind_linger` has passed. If the host does not close the channel, those leases are
dropped unreleased, as they are when a running `netvsc` is destroyed, and `stop` throws;
but if the host has withdrawn the channel, `stop` returns what did come back, empty leases
for the rest, and the device can be started on another offer. After a `start` that was
canceled or threw, `stop` returns the memory too, but for a receive buffer whose sharing
did not succeed: the bus releases that one itself. If the channel was not opened, all
three pieces are released, and `stop` has nothing to do. A received frame is copied, once,
to the caller's lease: its header is copied out and checked first, so what the host writes
to the shared buffer later changes a frame's bytes at most, never where they are read
from. A pending `receive` can be canceled or destroyed at any moment. It lives on one
core, the channel's, and the loop polls it after the bus and the interrupts.

**`storvsc`** owns a request's lease from the call until the host completes the request or
has closed the channel. After a timeout, a rescind or a corrupt ring, the caller is told
of the failure at once and the lease stays: it is released, not returned, when the
completion comes or in `stop`. `stop` waits for requests in flight for `drain_timeout`,
then closes the channel, and returns the rings. If the host does not close it, the leases
are dropped unreleased, as they are when a running `storvsc` is destroyed, and `stop`
throws unless the host has withdrawn the channel, as a `netvsc`'s does. A request can be
canceled only before it is sent. Its awaiter can be destroyed at any moment, and the host
may carry it out all the same. The controller outlives its disks and lives on one core,
the channel's.

**`read_host_time`** owns the memory it is given, and the bus releases it once the host
has let go, as after any channel. Its frame holds the channel and a 512-byte buffer, for
the packets. Canceling it or destroying its coroutine closes the channel.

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
  rescind, a corrupt ring, a HALT, a keepalive refused or not answered) is thrown by every
  `receive` and `try_transmit` until `stop`, as `io_failure`. Values: a full ring or no
  free slot, a cancellation, and a frame longer than the lease. Its conversion boundaries
  are where it calls the channel from `poll` and `try_transmit`, which remember a throw
  for the next call, and the close in `stop`, which goes on to the next piece of memory.
- `storvsc` and `storvsc_disk`: `start`, `stop`, `find_disks` and `open` throw what
  `storvsc.hpp` says at each, a `storvsc_error` when the controller's side of the host is
  at fault. A disk's requests throw as every `io::block_device`'s do: `io_failure` with
  `io_failure`, `timed_out` or `not_connected`; `state_conflict` for `closed` and
  `read_only`; `invalid_argument` for a bad request and, when the disk has shrunk,
  `out_of_range`. A failed request leaves the disk usable unless the controller failed;
  then every request throws the same until `stop` and `start`. Values: a cancellation, and
  `no_buffer_space` for no slot, no room in the ring or a busy disk. The conversion
  boundaries are where it calls the channel from `poll` and from a request, and the close
  in `stop`. Answers that make no sense are counted (`storvsc_stats`).
- `read_host_time`: `io_failure` (`host_timeout`) when no reading came in time,
  (`no_common_version`) when the host speaks no version that is understood, and what
  opening and using a channel throw. Values: a cancellation, and a message that makes no
  sense, which is passed over.
- Malformed frames and messages, frames beyond the slots and answers to nothing are
  dropped and counted in `netvsc_stats`; the device goes on.
- Host messages about nothing the bus knows, offers there is no memory for, completions nobody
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
most 15 MiB, of which the host uses about 2 KiB for a frame of 1500 bytes; and as many
frames being sent, and received and not yet taken, as the caller's `netvsc_slots` say.
With `most` the ring and the receive buffer are the limit: rings of 64 pages and a buffer
of 256 come to 2481 and 673 frames, for 80 pages of headers and records. 64 packets to a
poll and 64 messages to a range. Each answer has
10 s (`reply_timeout`), and each step of `stop` 1 s (`drain_timeout`). A host that has
said nothing for 5 s (`keepalive_idle`) is sent a keepalive, and given up after as long
again; each may take a quarter more. One timer counts that, and wakes an idle core every
1.25 s. `start` and `stop` are coroutines over those of `vmbus`; `receive` and
`try_transmit` have no frame and allocate nothing.

StorVSC: 64 requests in flight for all disks of a controller, fewer if the ring is short
(`geometry().queue_depth`); 256 KiB to a request, or the host's limit; blocks of 512 bytes
up to that limit; data aligned to 4 bytes; units 0 to 255. A request has 180 s
(`request_timeout`) and up to a quarter more, each answer while starting 10 s, and the
requests in flight at a `stop` 30 s. A busy disk is asked again for 10 s by `open` and
`find_disks`. Those, `start` and `stop` are coroutines; `find_disks` has 2 KiB in its
frame. `read_blocks`, `write_blocks` and `flush` have no frame and allocate nothing.

## Known hazards
- **An image that uses `idle_source` boots where others panic.** It defines `hal/x86_64`'s
  `vtr_local_apic_fallback`, so it runs without the x2APIC or the TSC-deadline timer, on
  the memory-mapped APIC if it must. It cannot also define an interrupt hook
  (`vtr/x86_64/interrupt_hook.hpp`): both replace the interrupt entry's route, and the
  link fails.
- **The clock and the idle source go together.** A deadline from another clock
  (`tsc_clock`, whose zero is another moment) arms the timer for the wrong time.
  `idle_source` reads its clock twice in a wait: without a valid reference TSC page
  (`page_valid`) each of those reads leaves the guest, as every other does.
- **One connection per interrupt source on KVM.** KVM reports the end of a message to the
  last route made for a SINT, so a host device that puts a message connection and an event
  connection on one source stops sending after its first full slot. Seen with
  `hyperv-testdev`; not with QEMU's VMBus, where `hyperv_vmbus_qemu` looks for it.
- **SINT 1 is the timer's** (`timer_source`) where the hypervisor has no direct timers.
  `idle_source` empties its slot before each wait: an expiry that finds it full raises no
  interrupt. KVM hides that, waking the halted core without one.
- **A host that never answers keeps the memory it was given.** No timeout makes that
  memory safe to use, so the guest is without it until the bus is unloaded (Ownership,
  above), also when it is about a channel the host has withdrawn: each such withdrawal
  costs what was shared. Size the slots and pools for a `close` that fails.
- **After a rescind the host's word is not proof on every host.** OpenVMM answers a
  teardown without asking the device, which it closes after the rescind, and no message
  says when. The bus takes no answer for 1 s: a device still writing then would write to
  memory the guest uses again (decision 0201, item 4).
- **A completion's transaction id is the host's word.** The channel checks only that some
  request is outstanding. Look the id up in an `io::op_table`; never index with it.
- **A `page` in a coroutine's frame is not on a page.** Frames are aligned to 64 at most,
  whatever they hold, and the compiler says nothing. Give the hypervisor static or heap
  pages: a `page` that is not at the start of one panics.
- **A `netvsc` destroyed without `stop()` loses memory.** The frames being sent and its
  work page are dropped, not released, as the host may still read them.
- **Frames nobody receives hold the host's buffers.** A device that is polled but not read
  keeps up to its slots, then drops what comes.
- **A write that failed may have been carried out,** in whole, in part or not at all, and
  so may one that timed out or was abandoned. Until the same blocks are written again,
  they may hold either content.
- **A flush that failed is not made good by the next.** The host may have dropped what it
  could not write. Write again what was written since the last flush that succeeded. For
  that reason the next flush also fails, once, if there were unflushed writes when the
  disk was reset, taken away or replaced, or when its controller was stopped, in good
  order or not. A forced write that fails says nothing of the writes before it.
- **One request that times out fails every disk of its controller,** until `stop()`. The
  host may still carry the late one out, and then on top of whatever came after it.
- **A lease may stay with the controller after its request has failed.** After a timeout,
  a rescind or a corrupt ring the host may still use the memory; `stop()` frees it, unless
  the host never says that it is done. A pool that is to go on needs that many leases
  more.
- **A `storvsc` destroyed without `stop()` loses memory,** as a `netvsc` does.

## Not supported
- Arm64 Hyper-V: discovery, hypercalls and register access differ (decision 0200, item 2).
- One real Hyper-V host has been tried, by hand (Windows build 26300: VMBus 6.0, NVSP 6.1,
  storage protocol 6.0; decisions 0202 and 0203 list what was seen). No automatic test
  runs there. The other versions, and hosts that are late, silent or wrong, are verified
  against the simulated host only, as QEMU's bus ends at 4.0 and has no such devices.
- Of the network adapter: a send buffer (other guests always offer one), subchannels,
  checksum and segmentation offloads, accelerated networking (a second, passed-through
  adapter), and changing the MTU or address while running. An 802.1Q tag travels beside
  the frame; a tag of type 0x88a8 stays in it, and what a host makes of that is not known.
  [MS-RNDIS] is not followed in three things (decision 0202): RESET is never sent, a QUERY
  without input has the offset Hyper-V wants, and one bad message is dropped without a
  HALT or RESET.
- Of the SCSI controller: hosts older than Windows 8's (protocol 5.1), subchannels, UNMAP,
  resets, DVD drives, the IDE and Fibre Channel controllers, and telling a swapped disk
  from the old one where the host does not say so (OpenVMM does not). That disks came or
  went is only counted (`bus_changes()`): the caller asks `find_disks()` which.
- Of the integration services: all but the time (shutdown, heartbeat, key-value pairs,
  backup), and following the host's time after the first reading (decision 0209).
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

- On the scripted hypervisor: `hyperv_test` (22 cases), `hyperv_synic_test` (14 cases),
  `hyperv_timer_test` (9 cases).
- VMBus on the simulated host: `hyperv_vmbus_message_test` (6 cases),
  `hyperv_vmbus_ring_test` (19 cases), `hyperv_vmbus_test` (60 cases),
  `hyperv_vmbus_growth_test` (5 cases), `hyperv_vmbus_channel_test` (22 cases).
- NetVSC there: `hyperv_netvsc_message_test` (8 cases), `hyperv_netvsc_test` (24 cases,
  the packet-device contract suite among them), `hyperv_netvsc_data_test` (26 cases),
  `hyperv_netvsc_keepalive_test` (23 cases).
- StorVSC there: `hyperv_storvsc_message_test` (14 cases), `hyperv_storvsc_test` (30
  cases, the block contract suite among them), `hyperv_storvsc_data_test` (42 cases),
  `hyperv_storvsc_loss_test` (22 cases), `hyperv_blank_disk_test` (11 cases).
- The time service there: `hyperv_time_sync_test` (14 cases).
- Fuzzed: `hyperv_host_fuzz`, `hyperv_vmbus_fuzz`, `hyperv_netvsc_fuzz`,
  `hyperv_storvsc_fuzz`, `hyperv_time_sync_fuzz`.
- Booted on QEMU/KVM (`platforms/x86_64-uefi/hyperv.cmake`): every part against QEMU's
  devices, with each CPU feature or property missing, and on several cores.
- `hyperv_footprint_absent`: an image that does not select this links none of it.
- Mutations: `tests/` has `mutations.json` and one for VMBus and for each device
  (`tools/mutate.py --spec`).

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

What a request costs the web app's image, with the timer's count written at every idle and
as it is now, when an earlier expiry stays armed (2026-12-23, the same machine, **QEMU/KVM
nested under Hyper-V** with `hv-stimer`, expiries by message; `wrk` for 5 s, three rounds
in turn, load average 1.9 to 2.4, medians, and ranges for the core time):

| | 1 connection, before | now | 24 connections, before | now |
|---|---|---|---|---|
| Exits a request | 4.02 | 3.02 | 0.29 | 0.23 |
| Core time a request, us | 29.6 (29.1 to 30.2) | 25.3 (24.9 to 25.5) | 2.81 (2.68 to 2.89) | 2.50 (2.48 to 2.54) |

Core time is as `hal/x86_64/README.md` measures it. Requests a second did not change beyond
the noise, and nothing is expected of a core that is never idle.

`hyperv_timer_demo` times the parts in the guest, the mean of a thousand calls (one boot
each, 2026-12-23, by vector on both):

| | **Hyper-V**, Windows build 26300 | **QEMU/KVM**, nested |
|---|---|---|
| a write of the timer's count | 645 ns | 3,622 ns |
| a wait whose deadline moved later, without the halt | 15 ns | 15 ns |
| a wait whose deadline moved nearer, without the halt | 541 ns | 3,614 ns |

On Hyper-V itself the exits and the core time of a request were not measured: the guest
cannot read them.

NetVSC: `hyperv_netvsc_bench` on the same machine and compiler, 2026-12-22, at 174d84cdd,
load 0.98 to 0.99, fastest of 5 runs
(`tools/bench/collect.py --preset linux-clang --runs 5 hyperv_netvsc_bench`). Each figure
is the driver's whole work for a frame, its buffer's trip from and to a pool included, and
the simulated host's as well, on the same core. That host is a minimum: it reads each
packet's header, answers it, and never touches a frame. A real host's hypercalls (signals
are masked here) and its mapping of pages are not in them.

| Benchmark | ns/op |
|---|---|
| netvsc: send 60 bytes, one at a time | 108.7 |
| netvsc: send 60 bytes, of 16 | 78.8 |
| netvsc: send 1514 bytes, of 16 | 79.2 |
| netvsc: receive 60 bytes, one at a time | 119.1 |
| netvsc: receive 60 bytes, of 16 | 88.2 |
| netvsc: receive 1514 bytes, of 16 | 105.0 |

StorVSC: `hyperv_storvsc_bench` on the same machine and compiler, 2026-12-22, at
ab40c97ff, load 0.47 to 0.59, fastest of 5 runs
(`tools/bench/collect.py --preset linux-clang --runs 5 hyperv_storvsc_bench`). These are
the driver against a simulated host on the same core, not any disk's speed: that host
reads each packet's header, answers it, and never touches the data. Each figure is a
request from the call to the coroutine's resumption. A real host's hypercalls (signals are
masked here), its mapping of pages and the disk itself are not in them.

| Benchmark | ns/op |
|---|---|
| storvsc: read 4 KiB, one at a time | 129.6 |
| storvsc: read 4 KiB, 32 in flight | 101.5 |
| storvsc: write 4 KiB, one at a time | 133.1 |
| storvsc: write 4 KiB, 32 in flight | 102.2 |
| storvsc: read 256 KiB, one at a time | 142.5 |
| storvsc: flush, one at a time | 120.9 |
