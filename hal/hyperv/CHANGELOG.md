# Changelog: hyperv

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0

- `testing::machine::no_memory` is gone: a machine without memory ends the program.
Usage guide unchanged: it is a test's.
- `kept_adapter::has_room(frames)`, and `netvsc`'s and `netvsc_further`'s
  (`io::bounded_packet_device`): whether the next sends find a place, asked before a
  packet is made.
Usage guide unchanged: the network asks, and a program does not.
- `testing::hypervisor::looks()` and `woken()`: an interrupt that came since the last poll
  ends the next sleep at once, as on the real machine. `testing::machine` asks it. An
  answer that the simulated host gave within a poll was seen only at the next deadline.
Usage guide unchanged: a program on the simulated machine sees its answers sooner.
- The host interrupts a core for the network's packets only while it sleeps, when the
  owner of its loop says so: `vmbus_interrupts::asks_before_sleep()`, `before_sleep()` and
  `attach(channel, channel_user::polls)`, over `ring_reader::set_quiet()` and
  `before_sleep()`; `kept_awake()` counts the sleeps that a packet refused. `guest` does
  it for its machine, and `asking_idle` for a program with a loop of its own. Without that
  word everything is as before. New hazard: "A loop that promises to ask before it sleeps
  must ask at every sleep".
Usage guide unchanged: a machine's loop does it, not a program.
- `vmbus_channel::readable()` tells the host of the room that it gave back. A reader that
  took one packet and then waited could leave a host asleep that waited for that room.
Usage guide unchanged: a wait ends as before.
- `kept_lanes`: a `kept_adapter` with a channel for each core of a program. `kept_adapter`
  is now `basic_kept_adapter<netvsc>`, with the same members and the same behavior.
Usage guide unchanged: hyperv-board's boards make it, not a program.
- `netvsc_lanes`: a network adapter with a channel for each core (decision 0292), on
  Hyper-V hosts that spread what they receive. Each other core has a `netvsc_further`, an
  `io::packet_device` of its own. New hazard: "A core that computes holds up the end of an
  adapter with several channels". `netvsc` is unchanged; its start and stop are templates
  that both share. No image uses it yet.
Usage guide unchanged: a machine's network does not use it yet.
- The simulated host (`testing::vmbus_host`) takes a guest whose cores are threads: its
  ring headers and event flags are atomic, `processors` says whose SynIC gets a channel's
  interrupts, and it looks at the guest's index again after its own is written, without
  which such a guest could miss an interrupt. `take_call` hands a hypercall of another
  thread to the host's own.
Usage guide unchanged: only tests see it.
- `vmbus_channel::unread()`: whether the host left something in the ring.
Usage guide unchanged: for the driver with several channels.
- The bus has calls for a driver with several channels: `find_further`, `give_up`,
  `post_further_closes` (before the first channel is given up, whose CLOSE ends the whole
  device for a host) and `holds`. A program without such a driver links none of them.
Usage guide unchanged: a program closes its devices as before.
- The simulated switch port (`testing::netvsp`) gives an adapter several channels and
  spreads frames over them by the guest's table (`testing/switch_spread.hpp`), with hosts
  that refuse, give fewer, are late or silent, do not obey the table, take a channel away,
  or keep offering it. RNDIS answers can come late or twice, by the message or its object.
  A `host_device` can leave messages about its own channel unanswered (`mute`).
  `guest_memory` reports memory released while a core has it, and a frame released on
  another core than its pool's, or while a frame in it is on its way. `netvsc` still uses
  one channel.
Usage guide unchanged: only tests see it.
- `netvsc_lane.hpp`: the frames of a network adapter's channel are a class of their own,
  `netvsc_lane`, on which `netvsc` is built. `netvsc` does what it did.
Usage guide unchanged: a program uses `netvsc` as before.
- `kept_adapter::tx_places()` and `tx_in_flight()`: for how many frames its ring always
  has room, and how many are on their way, for a machine whose cores share the adapter.
Usage guide unchanged: the network asks, and a program does not.
- `machine::clock()`: the reference clock, which each processor of the machine may read.
Usage guide unchanged: a program has its loop's clock.
- `shutdown_requested` has 25 KB less code in an image (Clang 20, x86-64).
- The frames that a withdrawn network adapter was sending go to the bus when the host does
  not answer, and are released when the machine leaves; before, they were lost.
  `kept_adapter::stands()` tells whether an adapter and the host owe each other anything.
  Usage guide unchanged: a program sees neither.
- `guest::needs_memory_back()`: a leave after which lent memory is somebody else's has its
  whole time, also when the host was just silent.
- `vmbus::waited_for()`, whether a coroutine waits for the bus or has a channel of it.
- `guest::on_bus(program)`: `run` as a task, for who has the loop already, as
  `hyperv-board` has. A second program on a machine that runs one panics.
- A machine knows its devices (decision 0269): `vm.run(program)` takes no list, as each
  device is made with its machine. New: `disk_controller`, whose `start()` finds the first
  controller by itself, `device`, the base for another driver, and
  `kept_adapter::receive(stop)`, for a program that has no buffers. `guest::poll` and
  `guest::wait` make a machine an event source for who has the loop. `storvsc` alone no
  longer takes a machine. The hazard "A device that `run` was not given hears nothing" is
  gone.
- A machine in one object (decision 0265): `machine` for an image and `testing::machine`
  on the simulated host, both a `guest`, whose `run` joins the bus, runs a program, stops
  its devices and leaves again, whatever goes wrong. `storvsc::start`,
  `storvsc_disk::open` and `read_host_time` take their memory from it, and their texts
  name the device. New: `kept_adapter`, a network card that outlives the host's adapters,
  and `shutdown_requested`, the host's wish that the machine goes off or starts again,
  with its simulated service. The usage guide is written on these. New hazards: "The yes
  to a shutdown is a promise" and "A device that `run` was not given hears nothing".
- `vmbus::disconnect` also leaves a bus whose contact or unload was never answered: it
  asks again, and takes a late answer. `vmbus::hold` keeps memory that a channel's packets
  named until the channel's rings are back. A `netvsc` destroyed while the host has its
  memory gives it to the bus, which releases it once the host lets go; before, it was
  lost.
- `vmbus_channel::owes_signal` and `signal_again`: a signal that the hypervisor refused is
  made up for, and a reader does not sleep on it.
- Fixed: `netvsc::stop` took a refused coroutine frame for a silent host. Canceled, it no
  longer goes on to the next message of its goodbye.
- Fixed in the simulated host: an unload also gives back memory whose teardown was
  answered within the linger, and a late or doubled answer to an open no longer reaches
  the next channel of the same number.
- `storvsc_disk::medium_stays`: its medium cannot be taken out, so a `fat::drive` takes it
  without `find_medium()` (decision 0262).
  Usage guide unchanged: a program sees no difference.
- First version (decision 0200): discovery and privileges, the hypercall page with
  `post_message` and `signal_event`, the reference TSC page as a clock, the SynIC, and
  synthetic timers as an executor's idle source, which also boots an image without the
  x2APIC or the TSC-deadline timer. It takes the `reference_clock` and leaves an earlier
  expiry armed when the next deadline is later: one VM exit fewer a request with one
  connection. Hazard: "A `page` in a coroutine's frame is not on a
  page".
- VMBus (decision 0201): version negotiation from 6.0 down to 4.0, offers, shared memory
  (GPADLs), channels with their rings, and channel interrupts to the owning core. New
  hazards: "A host that never answers keeps the memory it was given", "After a rescind the
  host's word is not proof on every host" and "A completion's transaction id is the host's
  word".
- NetVSC (decision 0202): the network adapter on VMBus as an `io::packet_device`, over
  NVSP 6.1 down to 4.0 and RNDIS, with 802.1Q tags, an MTU of up to 9000, and a keepalive
  that ends the device when the host no longer answers. New hazards: "A `netvsc` destroyed
  without `stop()` loses memory" and "Frames nobody receives hold the host's buffers".
- StorVSC (decision 0203): the synthetic SCSI controller on VMBus, and each disk behind it
  as an `io::block_device`, over protocol versions 6.0 and 5.1. New hazards: "A write that
  failed may have been carried out", "A flush that failed is not made good by the next",
  "One request that times out fails every disk of its controller", "A lease may stay with
  the controller after its request has failed" and "A `storvsc` destroyed without `stop()`
  loses memory".
- The time synchronization service (decision 0209): the host's time, asked for once. New
  hazards: "The host tells the time once in 5 s" and "A `read_host_time` given up can lose
  the service". The simulated service does both.
- The simulated host and its devices, for tests of other components, in
  `vtr/hyperv/testing/`.
- That host records a violation when the guest lends it memory it still has: until it
  answers the teardown, an unload or a contact, a rescinded channel's memory included.
  Usage guide unchanged: the calls are the same, and its examples lend nothing twice.
- Fixed: a `netvsc` or `storvsc` whose channel was being opened took the configuration of
  a second `start` before refusing it.
- A usage guide, [USAGE.md](USAGE.md), with examples on the simulated host and a set-up
  that two QEMU tests boot. The example that printed what the hypervisor offers is gone.
