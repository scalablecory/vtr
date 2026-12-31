# hyperv

Status: experimental (0.1.0). Decisions 0200 to 0203, 0209, 0265, 0269 and 0292.

Names: target `vtr::hyperv`, include `<vtr/hyperv/...>`, namespace `vtr::hyperv`.

A guest's side of Hyper-V's own interface, on x86-64: finding it, hypercalls, reference
time, the synthetic interrupt controller (SynIC), synthetic timers, VMBus, the bus of its
paravirtual devices, and on that bus the network adapter (NetVSC) and the SCSI controller
with its disks (StorVSC). QEMU/KVM offers all but those two devices under its `hv-*`
properties and `vmbus-bridge`, where they are tested. Written from Microsoft's Hypervisor
Top-Level Functional Specification (TLFS) and [MS-RNDIS], and what those do not cover from
notes on other implementations; decision 0200 lists what was read. How to use it:
[USAGE.md](USAGE.md).

API, for a program:
- `vtr/hyperv/guest.hpp`: `guest`, the machine as a program sees it: `run`, `trouble`,
  `first`, `pages`, `loop`; and `on_bus`, `poll` and `wait` for who has the loop already.
- `vtr/hyperv/machine.hpp`: `machine`, the `guest` of an image.
- `vtr/hyperv/disk_controller.hpp`: `disk_controller`, a machine's SCSI controller, whose
  disks are `storvsc_disk`s.
- `vtr/hyperv/kept_adapter.hpp`: `kept_adapter`, a network card that stays while the
  host's adapters come and go.
- `vtr/hyperv/shutdown.hpp`: `shutdown_requested`, which waits for the host's wish that
  the machine goes off or starts again; `answer_shutdown`, the service's messages.
- `vtr/hyperv/storvsc.hpp` and `vtr/hyperv/time_sync.hpp` (below), whose
  `storvsc_disk::open` and `read_host_time` also take a machine.
- `vtr/hyperv/guest_error.hpp`: `guest_error`, the codes of these, each text naming the
  device.
- `vtr/hyperv/device.hpp`: `device`, what a driver derives from to be known to its
  machine.

And for who makes a machine or a driver from parts:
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
  for other memory a device is given (`release` gives it up without waiting), `hold` for
  memory that a channel's packets named.
- `vtr/hyperv/vmbus_channel.hpp`: `vmbus_channel`, what a device driver uses: `try_send`,
  `try_receive`, `request_space`, and to wait, `readable` and `writable`;
  `vmbus_interrupts`, one per core that owns channels. `vtr/hyperv/asking_idle.hpp`:
  `asking_idle`, the sleep of a program's own loop, which asks them first.
- `vtr/hyperv/netvsc.hpp`: `netvsc`, a network adapter as an `io::packet_device`: `start`,
  `stop`, `receive`, `try_transmit`, `poll`, `link_up`, `stats`; `netvsc_slots`, how many
  frames it keeps track of, and `netvsc_slots::most`, as many as its memory can need.
- `vtr/hyperv/netvsc_lanes.hpp`: `netvsc_lanes`, that adapter with a channel for each
  core: `start`, `stop` and `poll` on the first, `lane_of`, `waits_for`;
  `vtr/hyperv/netvsc_further.hpp`: `netvsc_further`, another core's side of it, an
  `io::packet_device` too: `join` or `stay_out`, `poll`, `idle`.
- `vtr/hyperv/storvsc.hpp`: `storvsc`, a SCSI controller: `start`, `stop`, `find_disks`,
  `poll`, `stats`; `storvsc_disk`, a disk behind it as an `io::block_device`: `open`,
  `read_blocks`, `write_blocks`, `flush`, `changed`, `last_failure`.
- `vtr/hyperv/time_sync.hpp`: `read_host_time`, the host's UTC time, asked for once, in
  the place of a real-time clock; `answer_time_sync`, the service's messages.
- `vtr/hyperv/error.hpp`: `error`, the codes of what is thrown;
  `vtr/hyperv/netvsc_error.hpp` and `vtr/hyperv/storvsc_error.hpp`: `netvsc_error` and
  `storvsc_error`, those of the two devices.

Examples: `examples/boot_diary.hpp` (the time and a disk), which runs in an image
(`examples/hyperv_machine.cpp`), on the simulated host (`examples/hyperv_first.cpp`) and
on hosts with something wrong (`examples/hyperv_faults.cpp`); `examples/adapter_life.hpp`
(a network whose adapter is taken away, and the host's wish to restart), in an image
(`examples/hyperv_life.cpp`) and on the simulated host (`examples/hyperv_adapter.cpp`).

What those leave out, in `platforms/x86_64-uefi/demo/`: several cores
(`hyperv_smp_demo.cpp`); a channel of one's own, which is opened with `vmbus::open` and
attached to `vmbus_interrupts` (`hyperv_vmbus_demo.cpp`), also on another core than the
bus's (`hyperv_vmbus_smp_demo.cpp`). `find_disks` lists the units of a target; other
guests look at targets 0 and 1.

Untrusted input: the host's message slots and reference TSC page, fuzzed by `hyperv_host_fuzz`; its VMBus messages and rings, by `hyperv_vmbus_fuzz`; its NVSP and RNDIS messages, by `hyperv_netvsc_fuzz`, and on several channels, by `hyperv_lanes_fuzz`; its storage packets, SCSI results and disks' answers, by `hyperv_storvsc_fuzz`; its time messages, by `hyperv_time_sync_fuzz`; its shutdown messages, by `hyperv_shutdown_fuzz`
Footprint gate: `hyperv_footprint`

Compliance matrices (`research/protocols/compliance/`): `ms-rndis.md`.

## Files
- `include/vtr/hyperv/guest.hpp`, `src/guest.cpp`: the machine as its program sees it, and
  the run, from joining the bus to leaving it; `src/guest_clock.cpp` and
  `src/guest_storage.cpp`, the calls of the clock and the disks that take a machine;
  `include/vtr/hyperv/detail/guest_run.hpp`, the program's result;
  `include/vtr/hyperv/detail/run_end.hpp`, the rules of a run's end, as values: what it
  gives, what it tells, and how long it waits.
- `include/vtr/hyperv/device.hpp`: the base of a machine's devices, and their life.
- `include/vtr/hyperv/disk_controller.hpp`: the SCSI controller as such a device.
- `include/vtr/hyperv/guest_error.hpp`: the codes and texts of that layer, a domain of
  their own.
- `include/vtr/hyperv/machine.hpp`, `src/machine.cpp`: the machine of an image;
  `include/vtr/hyperv/detail/heap_pages.hpp`, its pages.
- `include/vtr/hyperv/kept_adapter.hpp`, `src/kept_adapter.cpp`: the network card that
  outlives its adapters; `include/vtr/hyperv/detail/kept_adapter_impl.hpp`, its bodies.
- `include/vtr/hyperv/kept_lanes.hpp`, `src/kept_lanes.cpp`: the same with a channel for
  each core of a program.
- `include/vtr/hyperv/shutdown.hpp`, `src/shutdown.cpp`: the shutdown service, its
  messages and the wait for a wish.
- `include/vtr/hyperv/detail/service_message.hpp`: what the messages of the integration
  services have in common.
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
- `include/vtr/hyperv/asking_idle.hpp`: an idle source that asks those before each sleep.
- `include/vtr/hyperv/vmbus.hpp`: the bus; `src/vmbus.cpp`, what callers ask of it;
  `src/vmbus_poll.cpp`, its exchange with the host; `src/vmbus_further.cpp`, what a driver
  with several channels asks besides.
- `include/vtr/hyperv/detail/condition_wait.hpp`: waits for a condition that a poll makes
  true.
- `include/vtr/hyperv/detail/slot_table.hpp`: the bus's slots, and the pages of more.
- `include/vtr/hyperv/netvsc_message.hpp`, `src/netvsc_message.cpp`: the adapter's
  messages, NVSP and RNDIS: writers, and parsers of the host's.
- `include/vtr/hyperv/netvsc_error.hpp`: the adapter's error codes, in a domain of their
  own, so that an image without it does not link their texts.
- `include/vtr/hyperv/netvsc.hpp`: the adapter;
  `include/vtr/hyperv/detail/netvsc_life.hpp`, its start and stop; `src/netvsc.cpp`, the
  single questions of a start and what a stop says; `src/netvsc_data.cpp`, its own
  messages and the host's control messages.
- `include/vtr/hyperv/netvsc_lane.hpp`: `netvsc_lane`, the frames both ways over one
  channel, which an adapter is built on;
  `include/vtr/hyperv/detail/netvsc_lane_impl.hpp`, its bodies, and
  `include/vtr/hyperv/detail/netvsc_records.hpp`, where its records lie.
- `include/vtr/hyperv/netvsc_lanes.hpp`, `src/netvsc_lanes.cpp`: the adapter with a
  channel for each core, the first core's side: asking for the channels, opening them,
  giving them away and getting them back; `include/vtr/hyperv/netvsc_further.hpp`,
  `src/netvsc_further.cpp`: the side of each other core.
- `include/vtr/hyperv/netvsc_spread.hpp`, `src/netvsc_spread.cpp`: the messages by which a
  host gives channels and spreads frames over them.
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
  tests, as are the next six.
- `include/vtr/hyperv/testing/machine.hpp`: a machine on the simulated host, for a program
  that takes a `guest`.
- `include/vtr/hyperv/testing/shutdown_model.hpp`: the shutdown service on that host.
- `include/vtr/hyperv/testing/dynamic_memory.hpp`: the guest's side of the Dynamic Memory
  handshake, for a test or a demo to say on a channel, to QEMU or to Hyper-V.
- `include/vtr/hyperv/testing/vmbus_host.hpp`: the simulated VMBus host;
  `tests/vmbus_fixture.hpp`, a guest on it.
- `include/vtr/hyperv/testing/netvsp_model.hpp`: a virtual switch port on that host, with
  one channel or several; `tests/netvsc_fixture.hpp`, the adapter on it,
  `tests/lanes_fixture.hpp`, the one with a channel for each core,
  `tests/threads_fixture.hpp`, that one with a thread for each core, and
  `tests/hand_guest.hpp`, a guest by hand on several channels.
- `include/vtr/hyperv/testing/switch_spread.hpp`: how that port spreads frames over its
  channels.
- `include/vtr/hyperv/testing/storvsp_model.hpp`: a SCSI controller with disks on that
  host; `tests/storvsc_fixture.hpp`, the driver on it.
- `include/vtr/hyperv/testing/blank_disk.hpp`: whether a disk of a test's own machine
  looks empty, before a demo writes to it. No proof: it reads the first MiB and the last
  64 KiB.
- `include/vtr/hyperv/testing/detail/vmbus_host_impl.hpp`,
  `include/vtr/hyperv/testing/detail/netvsp_model_impl.hpp`,
  `include/vtr/hyperv/testing/detail/netvsp_channels_impl.hpp`,
  `include/vtr/hyperv/testing/detail/storvsp_model_impl.hpp`: the longer bodies of
  the simulated host, the port and the controller.
- `tests/mutations.json`, `tests/vmbus_mutations.json`, `tests/netvsc_mutations.json`,
  `tests/netvsp_mutations.json`, `tests/lanes_mutations.json`,
  `tests/storvsc_mutations.json`, `tests/time_sync_mutations.json`: the mutations the
  tests kill.

## Ownership, cancellation, allocation
A `guest` is made before its devices and destroyed after them; a device that is left
behind makes the machine panic, and so does one that is destroyed while `run` works with
it. A `disk_controller` may be made in the program, a `kept_adapter` only before `run`. It
gives devices memory from the page heap, in whole
pages, which comes back when they stop. A `machine` takes four pages for itself, and one
at a time for the bus's records. What a silent host keeps is lent to nobody else; the
machine gets it back when the host lets it go, at the end of this `run` or of a later one,
and a machine that is destroyed before loses it. All of a machine is used on one core.

Below that layer nothing is allocated but coroutine frames: those of `vmbus`'s operations,
and of the drivers' that start and stop a device ("Limits and frames"). Each object that
shares a page with the hypervisor takes it from the caller: identity mapped, 4 KiB aligned
(`page` is), outliving the object, and touched by nothing else meanwhile. Every destructor
turns off what its constructor turned on, except a hypercall page the firmware locked. No
object is copied or moved. `idle_source` keeps pointers to its `reference_clock` and its
`synic`.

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
`disconnect` frees it. Memory that a driver named to the host in a channel's packets goes
with that channel's rings (`hold`): it is counted, freed and dropped with them. A `vmbus`
destroyed with memory still at the host drops those leases unreleased, so what they came
from must live as long as the program.

`vmbus` keeps offers and shared memory in slots: those the caller provides, then pages of
more from the source it was given, which go back when the bus is destroyed. It lives on one
core. A channel belongs to the core of the virtual processor it was opened for: that core
attaches it to its `vmbus_interrupts` once it is open and detaches it before it is closed.
No channel is open, and nothing waits, when a `vmbus` is destroyed. Cancelling an
operation of `vmbus`, or destroying its coroutine, is safe at any moment. An outgoing
packet's bytes are copied during `try_send`; a received packet is in the caller's memory.

The host interrupts for a packet that finds the ring empty. A core that polls its channels
does not need that while it is awake. The owner of its loop says
`vmbus_interrupts::asks_before_sleep()` once, before a channel is attached, and calls
`before_sleep()` each time before the core sleeps, which it does only on true.
`guest::wait` and `asking_idle` do both. The channels attached as `channel_user::polls`,
those of the network adapter, are then silent until that call. The others (disks, time,
shutdown) interrupt as ever. `kept_awake()` counts the sleeps that were refused.

**`netvsc`** owns a frame from `try_transmit` until the host completes it, and the three
pieces of memory `start` takes until `stop` returns them. `stop` waits for frames on their
way out for `drain_timeout`; closing the channel gets back the rest, after a rescind once
`rescind_linger` has passed. If the host does not close the channel, `stop` throws, and
returns the memory when it is called again after a `disconnect`. If the host has withdrawn
the channel and does not answer about it, `stop` returns empty leases for what the host
still has, and the device can be started on another offer. That memory and the frames
being sent are then the bus's, which releases them once the host has let go, at the latest
when the bus is left. When a running `netvsc` is destroyed the memory goes the same way,
but the leases of frames being sent are dropped, never released. After a `start` that was
canceled or threw, `stop` returns the memory too, but for a receive buffer whose sharing
did not succeed: the bus releases that one itself. If the channel was not opened, all
three pieces are released, and `stop` has nothing to do. A received frame is copied, once,
to the caller's lease: its header is copied out and checked first, so what the host writes
to the shared buffer later changes a frame's bytes at most, never where they are read
from. A pending `receive` can be canceled or destroyed at any moment. It lives on one
core, the channel's, and the loop polls it after the bus and the interrupts.

**`netvsc_lanes`** lives on the first core with the bus, and owns what a `netvsc` does.
The memory of its further channels comes from the caller's `pages`, on that core, and is
released there. Each `netvsc_further` belongs to another core, which alone sends and
receives on it, and releases the frames that it was given. `stop` waits, without a limit,
until each core has let go of its channel. A core goes on polling its lane until `idle()`,
and the first core the adapter: that is after `stop` when the host still has a frame. What
a host keeps of a further channel is the bus's, and `stop` returns all the same; until it
lets go the adapter starts with one channel. A `stop` that was canceled before every core
let go is called again. No lane or adapter is destroyed while a core uses it: that panics.
Nor is a `netvsc_further` before it is `idle()`, though the adapter may go before that.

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

**`kept_adapter`** has the memory of one adapter at a time, from the machine. A `receive`
waits across adapters, and can be canceled or destroyed at any moment. A frame's lease
goes back when the host has sent it, or was given a chance to; one that a silent host had
is counted as lost, and goes back when the host answers after all or the machine has left
the bus.

**`shutdown_requested`** has five pages of the machine's while it waits. The host's wish
is kept in the `guest` before the yes is sent, so a wait that is canceled in between does
not lose it.

### Errors
- `guest::run`: what the program threw, or what kept it from beginning: `vmbus::connect`'s
  failures, `io_failure` (`bus_silent`, `memory_kept`) and `out_of_space`. A program that
  returned gives its result, and one whose machine has a granted wish gives that wish:
  what failed besides is in `trouble()`. It can be called again after any end. Its
  conversion boundary is the end of the run, which keeps the program's failure while the
  devices stop.
- The calls that take a machine: a `guest_error` that names the device in the place of
  `host_timeout`, for a device that the host does not offer, and for no memory; otherwise
  as below.
- `kept_adapter`: an adapter that ends or does not start is no failure but a cable that is
  out, with `why_gone()`. `receive` and `try_transmit` throw `io_failure` (`adapter_kept`)
  when the host keeps the memory of an adapter that it still offers. Outside of
  the machine's `run` it panics, as the wait would have no end. Its conversion boundary is
  the work beside the program that keeps it.
- `shutdown_requested`: `out_of_space`. A service that is missing, silent or makes no
  sense is met again after a pause.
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
  what the caller asked. The bus stays usable. After a contact or an unload that was not
  answered it is left by a `disconnect` first, which asks the host again. Cancellation is
  a value: an empty optional or lease, or `false`.
- `vmbus_channel`: a full or empty ring is a value. `state_conflict` (`channel_ended`)
  once the host has withdrawn the channel; `protocol_failure` (`ring_corrupt`) once it
  wrote what cannot be true, after which only `close` is left; `io_failure` if the host
  could not be signaled, with the packet in the ring. A signal that was refused is owed
  (`owes_signal`): the next `try_receive`, or `signal_again`, makes up for it.
- `netvsc`: `start` and `stop` throw what `netvsc.hpp` says at each: a `netvsc_error` when
  the adapter's side of the host is at fault, an `error` from the bus and the channel.
  After either, `stop` is what is left to call. Once running, what ends the device (a
  rescind, a corrupt ring, a HALT, a keepalive refused or not answered) is thrown by every
  `receive` and `try_transmit` until `stop`, as `io_failure`. Values: a full ring or no
  free slot, a cancellation, and a frame longer than the lease. Its conversion boundaries
  are where it calls the channel from `poll` and `try_transmit`, which remember a throw
  for the next call, and the close in `stop`, which goes on to the next piece of memory.
- `netvsc_lanes`: as `netvsc`, and `start` throws `io_failure` (`host_timeout`) for a
  question about the further channels that is not answered; the next start on that offer
  does not ask. What ends one channel ends the adapter: that core's calls and the
  first core's throw it, and those of the others `state_conflict` (`closed`) once `stop`
  asks for their channels. Values: a refusal of
  channels, of one channel or of the table, and no memory for a further channel: the
  adapter runs with what it has (`further_channels`, `spreads`). `netvsc_further::poll`
  remembers a throw of its channel, as `netvsc::poll` does.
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

A machine's `run` waits up to 100 s for the host to let the machine go; 1 s when the
program failed or the host was silent in the last 5 s, unless somebody called
`needs_memory_back()`. A `kept_adapter` has 464 pages while there is an adapter: 128 for
its rings, 256 to receive in, 39 for headers and 41 for its records. It tries again after
1 s, then 2, 4 and so on up to 60. `shutdown_requested` takes four pages for its rings and
one for a message. An owed signal is repeated every 100 ms. Measured in
`guides_hyperv_demo` (Clang 20), these layers' frames have 56 to 1,328 bytes; `run` holds
some 1 KB while the program runs, and a `kept_adapter` some 2 KB. The objects: `machine`
1,936 bytes, `kept_adapter` 1,112, `disk_controller` 9,824.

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
`try_transmit` have no frame and allocate nothing. With several channels: as many as there
are cores, and a table of up to 128 entries. The host has 1 s (`offers_timeout`) to offer
those it promised, and 11 s to close them, all together.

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
- **A loop that promises to ask before it sleeps must ask at every sleep.** After
  `vmbus_interrupts::asks_before_sleep()`, one that sleeps without `before_sleep()`, or in
  spite of its false, sleeps through the network's packets until something else wakes it.
- **A host that never answers keeps the memory it was given.** No timeout makes that
  memory safe to use, so the guest is without it until the bus is unloaded (Ownership,
  above), also when it is about a channel the host has withdrawn: each such withdrawal
  costs what was shared. Size the slots and pools for a `close` that fails.
- **After a rescind the host's word is not proof on every host.** OpenVMM answers a
  teardown without asking the device, which it closes after the rescind, and no message
  says when. The bus takes no answer for 1 s (`rescind_linger`). That a device has stopped
  by then is an assumption: one that still writes would write to memory the guest uses
  again (decision 0201, item 4). How long Hyper-V's needs has not been measured; it wrote
  nothing in the 3 s after that second.
- **A completion's transaction id is the host's word.** The channel checks only that some
  request is outstanding. Look the id up in an `io::op_table`; never index with it.
- **A `page` in a coroutine's frame is not on a page.** Frames are aligned to 64 at most,
  whatever they hold, and the compiler says nothing. Give the hypervisor static or heap
  pages: a `page` that is not at the start of one panics.
- **A `netvsc` destroyed without `stop()` loses memory.** The leases of frames being sent
  are dropped, not released, as the host may still read them.
- **A core that computes holds up the end of an adapter with several channels.** It has
  its channel's rings until it polls again, so `netvsc_lanes::stop` waits for it, and
  there is no network on any core meanwhile. `waits_for()` names it, and `hv::lanes_board`
  prints a line about it after 5 s.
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
- **The host tells the time once in 5 s.** After a reading it is silent for that long, also
  to a channel opened anew and after the bus was left and connected again, so a second
  `read_host_time` waits, or fails with `host_timeout`. Keep the first reading and call its
  `unix_ns_at`: the reference time runs on. A reset of the machine ends the silence.
- **A `read_host_time` given up can lose the service.** When its deadline or a cancellation
  falls between the agreement on a version and the reading, about 1 ms, Hyper-V may withdraw
  the channel (2 of 3 tries). Whether it offers it again before a reset is not known.
- **The yes to a shutdown is a promise.** The host does not switch the machine off after
  it: a program that does not, or `platform::reset()`s on `off`, leaves a machine that
  Hyper-V shows as not reacting. "Turn Off", "Reset" and `Restart-VM` send no wish.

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
- Addresses, names and sockets: `hyperv-board` has them.
- Of the integration services: heartbeat, key-value pairs and backup; hibernation, which
  is refused; and following the host's time after the first reading (decision 0209).
- `machine` and `kept_adapter` have run on a real Hyper-V once (Windows 11, 2026-12-26). A
  leave after 47 MB of unflushed writes took no measurable time. An adapter that was taken
  away had its memory settled after 1026 ms, of which the bus's own wait is 1000, and the
  network came back with the next adapter. In the 3 s after that the host changed no byte
  of the 464 pages returned, neither then nor after a stop while frames were being sent.
  Not tried there: `shutdown_requested`, that is a stop or a restart that Hyper-V asks
  for; whether the host still sends out memory that it gave back; a second start of the
  guide's diary.
- Memory whose physical address is not its virtual one: what the host reads is listed by
  address, as in every image here.
- Auto-EOI, polled sources, periodic and lazy timers, timers 1 to 3, the APIC's registers
  as MSRs, extended and rep hypercalls, and the flush and IPI hypercalls.
- VMBus versions before 4.0; monitor pages (every signal is a hypercall); moving an open
  channel to another virtual processor; asking a device for subchannels; the optional
  features of 6.0; confidential VMs; devices with memory-mapped registers, whose address
  space the ACPI node describes.

## Verification
[tests/README.md](tests/README.md) says what each test, fuzz target and mutation list
covers. In short:

- On a scripted hypervisor: discovery, the clock, the timer and the interrupts.
- On a simulated host, in virtual time: the bus and its channels, the network adapter and
  the SCSI controller, which also pass the packet-device and the block contract suites,
  the time and shutdown services, and a machine's run from its start to its end; with
  hosts that refuse, are late, silent or wrong.
- Every parser of what the host says is fuzzed.
- Booted on QEMU/KVM (`platforms/x86_64-uefi/hyperv.cmake`): every part against QEMU's
  devices, with each CPU feature or property missing, on several cores; the guide's code.
- `hyperv_footprint_absent`: an image that does not select this links none of it.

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
