# hyperv's tests

On the scripted hypervisor (`hypervisor_model.hpp`):

- `hyperv_test`: discovery and each privilege, on scripted CPUID leaves; the hypercall
  page (enabled, locked by firmware, refused); message and event layouts, and every
  status; a message's input in one page, from a coroutine too, and a shared page at the
  start of one; the reference time's arithmetic, sequence 0, a change during the read and
  a page that never settles; the description and `errc` of the errors.
- `hyperv_synic_test`: the SynIC's start, end and reserved bits; messages, the pending
  flag and end of message; impossible sizes; event flags; timer counts, direct and by
  message.
- `hyperv_timer_test`: when the idle source writes the timer's count, by vector and by
  message: not for a later deadline; for a nearer one, after an expiry, an early expiry, one
  that comes during the write or one that never comes; and with a reference time that jumps
  ahead or back.

VMBus:

- `hyperv_vmbus_message_test`: the host's messages decoded, cut short, and with ids out of
  range.
- `hyperv_vmbus_ring_test`: each ring against indices set by hand: the layout, the ring's
  end cutting a packet at every place, full and empty, signals and interrupt masks,
  requests for space, and what a host cannot have written.
- `hyperv_vmbus_test`, on the simulated host (`vmbus_host.hpp`, in virtual time): each
  version from 6.0 to 4.0, no bus, no common version, a refusal; a bus the firmware left
  connected; offers; memory from 1 to 8190 pages; opening, closing, and doing it again; a
  host that refuses, is late, answers twice, never answers or has no buffers; a
  cancellation and a rescind at each of 60 moments of an open and close; unloading;
  messages about nothing the bus has, and random ones. Rescinds, on a host that then
  answers, late or before its device is done, and on one that does not: memory at every
  stage of its sharing, ten withdrawals and re-offers, a device that still writes to the
  rings, late answers once the channel id and the slots are used again, and a disconnect
  meanwhile. The host checks the guest as it goes: no message out of turn, and no shared
  page released, or lent again, before the host let go of it and said so.
- `hyperv_vmbus_loss_test`: a contact, a leave or an unload that got no answer, or a late
  one, and the bus used again after it; memory that a channel's packets name, which comes
  back with the channel's rings, however late.
- `hyperv_vmbus_host_test`: that the simulated host notices memory lent twice, that of a
  withdrawn channel it never answered about included, and is content once it gave the
  memory back or refused it. Also that memory released while a core has it is reported,
  and a frame released on another core than its pool's.
- `hyperv_vmbus_growth_test`: offers and shared memory beyond the caller's slots, over three
  pages of the bus's own; no slots of the caller's at all; and no memory for more.
- `hyperv_vmbus_channel_test`: 5000 packets there and back; signals, and those that are
  refused, for a packet and for space; a host that waits for room while the guest waits to
  read; several waits for space at once; completions that answer nothing; ids checked by
  an `io::op_table`; the end of a channel seen from its own core and another; corrupt
  rings; the Dynamic Memory handshake with the answers of QEMU and of Hyper-V.
- `hyperv_vmbus_sleep_test`: when the host interrupts a core that polls its channels:
  awake, asleep, and falling asleep, with each half of the host's write at every place
  between the last look and the sleep; packets that nobody reads; two channels, and one
  that goes; an idle source that asks; a promise that comes too late. And 40,000 packets
  with a thread for the host, near the moment at which the core falls asleep: without the
  fence between the unmasking and the look it loses one.

NetVSC, on a virtual switch port (`netvsp_model.hpp`) of that host, which checks every
message of the driver's and can behave as Hyper-V does by the guests' accounts, or as
OpenVMM:

- `hyperv_netvsc_message_test`: the bytes of each message written; the host's parsed from
  copies of their exact size; the description and `errc` of the adapter's errors.
- `hyperv_netvsc_test`: the packet-device contract suite on three kinds of host; each step
  of starting refused, answered wrongly, late or never, or canceled, and which memory
  `stop` returns after it; the MTU; as many slots as the memory can need; stopping, with
  frames in flight both ways; rescinds; a host that does not let go; a device destroyed
  while it runs.
- `hyperv_netvsc_data_test`: frames wherever they lie in memory and however they are
  packed; tags; a link that loses, repeats, reorders and damages; every slot, ring and
  lease run out; a core that sleeps with frames in the ring, until there is room for their
  answers; keepalives, link changes and HALT; and a host that lies about each
  offset, length, count, id and channel, or changes a message after sending it.
- `hyperv_netvsc_keepalive_test`: the driver's own keepalives: what puts one off and what
  does not; the answer in time, late, to another question, a failure or missing; no room
  for it in the ring; and the timer gone after a stop, an end or a destroyed device.

The same port with several channels (decision 0292). A guest by hand (`hand_guest.hpp`)
shows that the model does what the driver's tests rest on:

- `hyperv_switch_spread_test`: how the switch spreads frames, without a host
  (`switch_spread.hpp`): Microsoft's published values of the hash, over IPv4 and IPv6;
  tags and fragments; the kinds that the guest named; UDP by its ports, as asked, or
  never; what the switch says that it can do, byte for byte as one real Hyper-V said it;
  the table's entry obeyed, ignored, missed by one, or missed now and then; malformed
  parameters.
- `hyperv_netvsp_channels_test`: channels asked for and given, refused, too few, promised
  and never offered, late, or never answered; an OPEN refused or not answered; a GPADL or
  a teardown of one channel not answered; one RNDIS question answered late, twice or
  never; offers that outlive the first channel; everything on the first channel before the
  table, and by the table after it; a table refused, not answered or not obeyed; UDP by
  its ports though the host names no hash of it; the host's own table for sending, after
  each of the guest's, twice, or at any time; frames sent and completed on each channel;
  the receive buffer shared or divided; one channel or the whole adapter taken away; the
  further ones given up without a wait, to a host with and without room for the messages,
  and to one that has forgotten the guest; the newest offer of a channel found; the next
  guest after a close or a leave of the bus; and each thing that a guest must not do, as a
  violation.

The driver with a channel for each core on that port (`lanes_fixture.hpp`). One thread
plays all the cores, but in `hyperv_netvsc_lanes_threads_test`. The
fixture reports memory that goes back while the host has it, while a core has the lane, or
on another core than its pool's, and a change of a lane without its ring to the other
core:

- `hyperv_netvsc_lanes_test`: the packet-device contract on a further lane, and how many
  frames it says that it has places for, against a host that reads none; the core of each
  table entry, also of a short table, and the channel of each core; and the start, wait by
  wait: a core that comes late, stays out, or has frames of the last life; hosts that
  cannot spread, refuse, give fewer, promise more, are late, or say nothing to one
  question, after which the next start asks none; an offer from the last life; a channel
  without memory, refused, or withdrawn before and after the cores have theirs; a filter
  refused or not answered; a start canceled at each moment.
- `hyperv_netvsc_lanes_end_test`: the end, step by step: a core that computes, or never
  looked; a canceled stop; frames under way, completed late or never; a host that sends
  without a pause, that is silent to a keepalive, or that does not answer the filter or
  the HALT; a lane whose ring has no room; one channel withdrawn or broken, also while its
  core lets go of it, all withdrawn, the bus left; memory that the host keeps, of a
  further channel, of the first, or of the receive buffer alone; an adapter destroyed
  right after its stop, before its cores looked, while the host keeps a lane's memory, or
  while a core has its lane; and a lane destroyed before its core gave its frames back.
- `hyperv_netvsc_lanes_random_test`: random machines with one to eight channels, 24 kinds
  of fault, cores that stand still and ends at any moment, through four lives each.
- `hyperv_netvsc_lanes_threads_test` (`threads_fixture.hpp`): a real thread for each of
  four cores, on real time, with rings that order nothing and a panic for a core that
  nobody rings: frames both ways; a host on a thread of its own that sends as the first
  core falls asleep; a join beside a start; a stop beside cores that take their lanes; a
  lane that breaks beside the first core's look or its stop; a channel withdrawn while its
  core lets go of it; frames released beside the next start. On `linux-tsan` a race fails
  it, a planted one too (`lanes_mutations.json`).

StorVSC, on a SCSI controller with disks (`storvsp_model.hpp`) of that host, which checks
every packet, reads and writes the guest's memory when it carries a command out, and
records a violation if a command's data changed or was released before that:

- `hyperv_storvsc_message_test`: the bytes of each packet and command; results, sense data
  and disks' answers parsed from copies of their exact size; what each result means.
- `hyperv_storvsc_test`: the block contract suite with blocks of 512 and 4096 bytes, with
  and without forced writes, and on a disk that knows no caching page; each step of
  starting refused, answered wrongly, never, or canceled; stopping; what a disk says it
  is; several disks; a disk over 2 TiB.
- `hyperv_storvsc_data_test`: writes never completed, completed late, short, with an
  error, with sense data, twice, or under a wrong number; flushes refused, lost, or behind
  a reset; forced writes with and without the disk's help; rescinds, corrupt rings, disks
  that are taken away, replaced, resized or write-protected; the largest transfer from any
  place in a page; every slot in use and a full ring; callers that go away.
- `hyperv_storvsc_loss_test`: writes not yet flushed when the disk is reset, replaced or
  taken away, whoever hears of it, or when the controller is stopped, rescinded or timed
  out; writes, flushes and forced writes in flight across that; the loss told once, to
  someone who hears it; and nothing told when nothing was lost.
- `hyperv_blank_disk_test`: which disks a demo takes for blank, with blocks of 512 and 4096
  bytes: not one with a file system's superblock at byte 1024, with data only at 64 KiB or
  only in its last block, whose reads fail or come short, or that is too small to judge.

Fuzz targets: `hyperv_host_fuzz` (any message slot, event page and reference page),
`hyperv_vmbus_fuzz` (any channel message; rings whose indices, flags and data change at
any moment), `hyperv_netvsc_fuzz` and `hyperv_storvsc_fuzz` (the message parsers, and the
driver on a port that says anything at any time; StorVSC's also swaps disks, and checks
that no flush answers for writes to another). On 2026-12-22, two minutes each and two and
a half for the last: 16.5 million, 34.2 million, 179 thousand and 682 thousand runs, no
finding. `hyperv_lanes_fuzz` (the driver with three channels and three cores, one of which
may stand still, on such a port): one minute on 2026-12-31, 38,865 runs, no finding.

Booted on QEMU/KVM (`platforms/x86_64-uefi/hyperv.cmake`):

- `hyperv_direct_qemu` and `hyperv_message_qemu` (timers by vector and by message) run
  every part but VMBus against `hyperv-testdev`; `hyperv_no_apic_features_qemu` and its
  variants the same without the x2APIC, the TSC-deadline timer or both;
  `hyperv_apic_msrs_qemu` and `hyperv_smp_apic_msrs_qemu` with interrupts sent and ended
  through the hypervisor's MSRs;
  `hyperv_no_kvm_leaves_qemu` without KVM's own leaves; `hyperv_smp_qemu` and its variants
  on four cores.
- `hyperv_timer_direct_qemu` and `hyperv_timer_message_qemu`: the idle source's timer, left
  armed for a later deadline, written for a nearer one, waking the core early, expiring
  early, already past, and left armed by another idle source. The image passed on a real
  Hyper-V too, by vector (2026-12-23, Windows build 26300).
- `hyperv_absent_qemu` and the `hyperv_without_*` tests refuse, by name, a guest with a
  property missing; `hyperv_no_timer_qemu` panics by name.
- `hyperv_vmbus_qemu`: VMBus against `vmbus-bridge` and `hv-balloon`, every message QEMU
  implements, with the Dynamic Memory handshake on the channel; `hyperv_vmbus_smp_qemu`,
  the channel on another core than the bus's; `hyperv_vmbus_absent_qemu` and
  `hyperv_vmbus_no_device_qemu`, no bus and no device.
- `guides_hyperv_qemu` and `guides_hyperv_absent_qemu`: the image code of the usage guide,
  on a host without the time service and on a machine without Hyper-V.

The mutations that the hosted tests kill are in `mutations.json` here, with
`vmbus_mutations.json`, `netvsc_mutations.json`, `storvsc_mutations.json` and
`time_sync_mutations.json` for the parts of those names, `netvsp_mutations.json` for the
simulated switch port with several channels, `lanes_mutations.json` for the driver with a
channel for each core, and `guest_mutations.json` for a program's
machine, `kept_adapter` and the shutdown service (`tools/mutate.py --spec`).

The time service, on `time_sync_model.hpp`, which speaks either version of a reading and
checks that each answer is one:

- `hyperv_time_sync_test`: every answer's bytes, from copies of the messages' exact size;
  versions agreed and refused; readings that cannot be true; and a reading taken from a
  host that is honest, silent, gives no time, a probe first or nonsense, withdraws the
  service, or is not waited for. A second reading within 5 s waits for the host.
- `hyperv_diary_test`: the usage guide's program started twice in one boot, which asks for
  the time once. `guides_hyperv_demo`, with that program written on the drivers alone, did
  the same on a real Hyper-V: ten boots of 0.6 to 0.7 s on 2026-12-24 (Windows build
  26300), each with its diary written.
- `hyperv_time_sync_fuzz`: any message after any agreement, and whole readings with
  messages changed or cut. On 2026-12-22, one minute: 1.2 million runs, no finding.

A program's machine, on the same host, whose memory is watched for a page that comes back
while the host has it:

- `hyperv_guest_test`: a run's result, and the program's own failure before any other; the
  devices stopped and the bus left after each end; no memory to share; a host that is
  silent about the bus, the clock, a device or the leave, how long that is waited for, and
  the run after it; an interrupt between the last poll and the sleep; a text for each
  code.
- `hyperv_run_end_test`: the rules of a run's end as a table: for each way in which a
  program, a device and the host can end, what `run` gives, what it tells, and how long
  it waits.
- `hyperv_device_test`: when a device may be made and destroyed, and the panics of the
  other moments; the order in which devices are polled and stopped; the frames for a last
  stop.
- `hyperv_guest_memory_test`: each coroutine frame of a run refused in its turn, alone and
  with all that follow: the run ends by a name, and the machine leaves the bus.
- `hyperv_kept_adapter_test`: adapters that are taken away, unplugged, silent, not to be
  started or kept by the host, each by its reason and with the pause after it; a receive
  across them; the frames and the pages that are lost, counted; a place for as many frames
  as it says, while the host reads none; the frames in
  the card's own page; a card outside of `run`, one that is made too late, and a machine
  that is destroyed before its card.
- `hyperv_shutdown_test`: each message, from copies of its exact size; a wish early, late,
  in the instant of a cancellation, or beside a failure of the program; a service that is
  switched off and on, that reads no answers, that cannot be signaled or that writes
  without end.
- `hyperv_shutdown_fuzz`: any message after any agreement.
- `hyperv_adapter_runs`, `hyperv_faults_runs` and `hyperv_first_runs`: the guide's
  programs.

What only the simulated host shows: versions 5.0 and later, rescinds, refusals, late,
double and missing answers, a host short of buffers, a host that waits for space, and all
of NetVSC, StorVSC, the time and shutdown services and `kept_adapter`.
