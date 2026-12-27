# virtio

Status: preview (0.4.0). Decision 0020.

Names: target `vtr::virtio`, include `<vtr/virtio/...>`, namespace `vtr::virtio`.

Drivers for the network card and the disk of a virtual machine (VIRTIO 1.2), for an image
without an operating system. They name no platform: a driver reaches its device through the
`virtio::transport` concept and its memory through the device's `machine::dma_domain`
([decision 0039](../../design/decisions/0039-typed-addresses-and-dma-domains.md)). They
are not the host's side of virtio, and not for a process on Linux.
[USAGE.md](USAGE.md) shows them in use.

- virtio-net as an `io::packet_device` and `io::event_source`; with several queue pairs
  (decision 0037) each pair is one, for the core that owns it.
- Checksum and TCP segmentation offload, mergeable receive buffers, indirect
  descriptors, event indexes and link state, each used when the device offers it.
- virtio-blk as an `io::block_device` and `io::event_source` (decision 0051): read, write,
  flush and FUA.
- Virtio over PCI, the modern interface, with MSI-X; split virtqueues.

API: `vtr/virtio/disk.hpp` (`disk`, `is_disk`) and `vtr/virtio/card.hpp` (`card`,
`is_card`), each a device that starts with one call on a `pci::host` ([decision
0265](../../design/decisions/0265-drivers-for-firmware-and-hypervisors-in-one-call.md)).
Below them, for a program with its own registers, memory or vectors: `vtr/virtio/net.hpp`
(`net_device`, `net_queue`), `vtr/virtio/blk.hpp` (`blk_device`),
`vtr/virtio/timed_disk.hpp` (`timed_disk`, the same with a time limit),
`vtr/virtio/pci_transport.hpp` (`pci_transport`, `basic_pci_transport<Queues>`),
`vtr/virtio/transport.hpp` (`transport`, `wide_config_transport`) and
`vtr/virtio/virtqueue.hpp` (`split_queue`). The contracts are in the headers' comments.
`vtr/virtio/testing/sim_pc.hpp` (`sim_pc`) is a simulated machine for a program's tests.

Examples: `examples/virtio_first.cpp` (a machine counts its starts, on a simulated
machine), `examples/virtio_faults.cpp` (the same on six disks that fail or are not ours),
`examples/virtio_frames.cpp` (a lamp switched by bare frames), `examples/virtio_disk.cpp`
and `examples/virtio_network.cpp` (an image's disk and its network card, booted by
`guides_virtio_qemu` through `examples/virtio_image.cpp`).

Untrusted input: what the device writes (used-ring ids and lengths, received frames, configuration), fuzzed by `virtio_used_ring_fuzz` and `virtio_blk_fuzz`, and where its PCI capabilities put its registers, fuzzed by `virtio_pci_fuzz`.
Footprint gate: `virtio_footprint`, `m1_footprint_uefi`.
Compliance matrices (`research/protocols/compliance/`): `virtio-1.2.md`.

## Files

Header-only.

- `include/vtr/virtio/disk.hpp`: `disk`, a machine's disk that starts with one call, with
  `disk_options`, `disk_error` and `is_disk`; bodies in
  `include/vtr/virtio/detail/disk_impl.hpp`.
- `include/vtr/virtio/card.hpp`: `card`, the network card in the same way, with
  `card_options`, `card_error` and `is_card`; bodies in
  `include/vtr/virtio/detail/card_impl.hpp`.
- `include/vtr/virtio/detail/machine_function.hpp`: what the two share: their registers,
  bus mastering and rings.
- `include/vtr/virtio/transport.hpp`: the `transport` and `wide_config_transport`
  concepts, how a driver reaches its device's registers (PCI, or the device model in
  tests).
- `include/vtr/virtio/pci_transport.hpp`: `pci_transport`, the modern PCI interface:
  capabilities, BAR mapping and MSI-X programming.
- `include/vtr/virtio/virtqueue.hpp`: `split_queue`, the driver side of a split
  virtqueue in caller-supplied DMA memory (little-endian CPUs only).
- `include/vtr/virtio/net.hpp`: `net_device` and its per-queue-pair `net_queue`
  (`io::packet_device`), with `net_config`, `net_stats`, and `init_error` with its words
  (`describe`); its member functions' bodies are in `include/vtr/virtio/detail/net_impl.hpp`.
- `include/vtr/virtio/blk.hpp`: `blk_device` (`io::block_device`), with `blk_config`,
  `blk_stats`, and `blk_init_error` with its words (`describe`); its member functions'
  bodies are in `include/vtr/virtio/detail/blk_impl.hpp`.
- `include/vtr/virtio/timed_disk.hpp`: `timed_disk`, a `blk_device` whose every request
  ends: after a time, or when the disk gives up (decision 0246).
- `include/vtr/virtio/legacy.hpp`: `legacy::blk_device`, the block device in the old
  form (every failure a code) for callers not yet converted.
- `include/vtr/virtio/testing/sim_pc.hpp`: `sim_pc`, a simulated machine with virtio disks
  and cards that can be silent, broken or pulled out.
- `include/vtr/virtio/testing/sim_blk_device.hpp` and
  `include/vtr/virtio/testing/sim_net_model.hpp`: the models of the disk and of the card;
  the card's bodies are in `include/vtr/virtio/testing/detail/sim_net_model_impl.hpp`.

### Starting with one call

`disk::start` and `card::start` do for a `pci::address` what a program did by hand: they
map the registers with the bus mastering off, reset the device, take the rings from the
page heap, negotiate, program the interrupt (entry 0, and entry 1 for a change of the
configuration on a disk) and only then let the device use the bus. After a throw the
object holds no memory and the device does no DMA. An object remembers the addresses that
the device's registers had, and gives them back to one that was pulled out and put in
again.

### PCI transport

`find` is `probe` for a device that whoever had it before may have left running: it turns
the bus mastering off, and the caller turns it on after the reset.

`probe` finds the common, notification, ISR and device configuration structures through
the capability list, translates their BARs through a `pci::host_bridge` and maps them. It
passes over a structure whose offset or notify multiplier VIRTIO 1.2 forbids (4.1.4: an
unaligned register access faults on Arm); a device with no usable one is refused. The list
walk is bounded. An MSI-X table that ends past its BAR is not mapped, and the device is
then used without MSI-X.

One transport may probe device after device: a probe forgets the last one, and after a
refused probe the transport has no device, so a driver's `init` fails. Shut the driver
down first: a probe while a queue is set up panics, because that device would go on
writing to the driver's memory. A driver's `init` on a running driver shuts it down by
itself, so with two transports, one for each device, the order takes care of itself.

### virtio-net features

Negotiated when the device offers them, each with the software path kept:

- `VIRTIO_F_RING_EVENT_IDX` (`net_config::event_idx`): notifications and interrupts are
  suppressed by ring index; a burst of received frames raises one interrupt and reposting
  receive buffers does not notify a device that is not short of them.
- `VIRTIO_NET_F_CSUM` (`net_config::checksum_offload`): `capabilities()` reports
  `tx_checksum_offload`, the stack then writes only the pseudo-header sum in TCP and UDP
  headers (`ip::partial_checksum`), and the driver marks unfragmented IPv4 TCP/UDP frames
  NEEDS_CSUM. Other frames carry complete checksums.
- `VIRTIO_NET_F_GUEST_CSUM`: a frame marked DATA_VALID or NEEDS_CSUM is reported through
  `rx_checksum_ok()`; `net::receive_loop` passes it to `stack::input`, which skips the TCP
  or UDP check for that frame (never for a reassembled datagram) and still checks IPv4.
- `VIRTIO_NET_F_MRG_RXBUF` (`net_config::mergeable_rx`): a receive buffer is one
  descriptor (the device writes the 12-byte header at its start, then the frame), so a
  queue of n descriptors holds n receive buffers instead of n / 2, each of at least 1526
  bytes (`rx_buffer_bytes()`; 1514 without). The header's `num_buffers` says how many
  buffers the packet used: more than one is gathered by copying into the caller's lease
  (`rx_merged`; `rx_too_long` if it does not fit), and every buffer goes back to the
  ring. A `num_buffers` of 0, or larger than the used entries the device has returned
  (it must return them together, 5.1.6.4.2), is a device error: counted in `bad_used`,
  the packet and every entry it claims are dropped and reposted, and nothing past what
  the device returned is read. A packet whose first entry is refused leaves its count
  unknown, so every entry the device has returned is dropped and reposted
  (`rx_discarded`). Frames never exceed 1514 bytes (no GUEST_TSO), so QEMU puts each in
  one buffer.
- `VIRTIO_NET_F_HOST_TSO4` and `HOST_TSO6` (`net_config::segmentation_offload`),
  accepted together and only with CSUM (5.1.3.1): `capabilities()` reports
  `tso_max_frame` (14 + 65535), and `try_transmit_segmented(lease, segment_size)` (the
  `io::segmenting_packet_device` concept) sends an IPv4 or IPv6 TCP frame of several
  segments, its checksum field the pseudo-header sum over the whole length; the device
  cuts it (`tx_segmented`). Refused (`invalid_argument`) for anything else: not TCP, IPv6
  extension headers, an IPv4 fragment, no payload, and a frame carrying CWR, whose ECN bit
  would need HOST_ECN (the TCP sender never puts that segment in a burst). The netstack
  uses it through `stack::use_segmentation(large_pool)`.
- `VIRTIO_F_INDIRECT_DESC` (`net_config::indirect_desc`): a transmit chain (header and
  frame) is a two-entry indirect table in the driver's DMA area (48 bytes per slot,
  counted in `memory_needed`), so it takes one ring slot and a queue of n descriptors has
  n frames in flight instead of n / 2. Receive chains do not use it: with MRG_RXBUF they
  are one descriptor already, and without it they stay two direct descriptors, so the
  device reads no table per received frame.
- `VIRTIO_NET_F_STATUS`: `link_up()`, and `link_changed()` to call on the config-change
  interrupt (`net_config::config_vector`) or periodically.
- DEVICE_NEEDS_RESET: `link_changed()` also reads the device status. A device that set
  the bit is reset and stopped: its buffers are released after the reset, the link is
  reported down, a waiting receive fails with `io_failure` (its lease back in its pool),
  and `stats().needs_reset` counts it. Initializing it again is the composition's choice.

Configuration fields are read at their own width and the MAC under an unchanged
configuration generation. MSI-X vectors outside the table, or ones the device does not
take, fail `init` with `init_error::vector_rejected`. The queue size is rounded down to a
power of two.

GUEST_TSO is not used: the device would hand the guest frames of up to 64 KiB, and every
receive lease that the stack swaps in would have to hold one.

### virtio-blk

VIRTIO 1.2 section 5.2. One request queue; each request is a three-descriptor chain
(header, the lease's data mapped through the DMA domain, the status byte) from a fixed set
of `QueueDepth` triples (`queue_size / 3` at most); the header and status live in memory
the driver takes at init (`memory_needed`). Features accepted: SIZE_MAX (bounds the
transfer limit; one below the block size fails init with `bad_geometry`, since a request's
one data segment would break it), SEG_MAX (a `seg_max` of 0 fails init with
`bad_geometry`), RO, BLK_SIZE (the logical block size; one not a power of two from 512 to
64 KiB falls back to 512), FLUSH (without it the device has no volatile cache: flush
completes at once, and FUA is a plain write), VERSION_1 and EVENT_IDX. Sectors are always
512 bytes on the wire: LBAs are scaled by the block size. A FUA write is the write followed
by a flush on the same triple (virtio-blk has no FUA bit), completed when the flush is.
Configuration is read with the generation loop (bounded; a device whose generation never
settles fails init).

The device's answers are untrusted: a used length shorter than the status byte (or, for a
read, the data plus status) and a status other than OK fail that request alone; a used id
that is not the head of a triple in flight is counted (`bad_used`) and ignored.

### Queue pairs and cores

One core per queue pair. With `MaxPairs > 1`, `init` (core 0) negotiates CTRL_VQ and MQ
and uses the smallest of the device's `max_virtqueue_pairs`, `MaxPairs` and
`net_config::max_pairs`. Give it the number of cores that will start pairs: the device
spreads flows over every pair it enables, and one that no core starts has no receive
buffers, so its flows are lost; 1 negotiates no MQ at all. The pair count is set through
the control queue (a bounded wait, `control_poll_attempts`; a refusal leaves one pair,
counted in `stats().control_rejected`). Pair 0 is started by `init`; each other core starts
its own with `queue(i).start(pool)` from its own pool, and then alone uses that
`net_queue`: nothing in it is shared, so it takes no atomics. Pair i's receive interrupts
use MSI-X entry `rx_vector + i`. `link_changed` and `shutdown` are core 0's; `shutdown`
releases every pair's buffers into their pools, so it runs after the other cores have
stopped. A DEVICE_NEEDS_RESET seen by `link_changed` while they run resets the device,
releases pair 0 and sets an atomic stop flag (the one atomic, several pairs only); each
other pair releases its own buffers at its core's next `poll`. With one pair there is no
control queue (its state is an empty member). A `max_virtqueue_pairs` outside 1 to 0x7fff
is not taken, and the device is driven as one pair without MQ: 0 and values past 0x8000
break 5.1.4.2, and 0x8000 would put the control queue at an index that no 16-bit queue
index can name.

Interrupts (MSI-X entry `rx_vector`, and `config_vector` for link changes) only need to
wake the core; the run loop polls the driver. Transmit interrupts are suppressed.

## Ownership, cancellation, allocation

Every lease posted to a device stays owned by the driver until the used ring returns it,
or until `shutdown()` (also the destructor) resets the device and then releases it. The
driver keeps pointers to its transport, its DMA domain and its memory, which must outlive
it; the receive pool too.

Each lease is mapped with the direction of its transfer when it is posted and unmapped when
the device gives it back; the ring memory once at init, unmapped after the reset. A mapping
that the domain refuses is a counted resource failure (`net_stats::dma_map_failures`): a
send fails with `no_buffer_space`, a receive buffer waits unposted until a later `poll()`,
and init fails with `no_memory` if the rings are unreachable.

Receive swaps the caller's empty lease into the ring for the filled one, whose active
region is the Ethernet frame (with mergeable receive buffers it starts 12 bytes in, after
the header the device wrote). A caller buffer too small to post (`rx_buffer_bytes()`) gets
a copy, and a frame that does not fit it completes with `message_too_long` (counted in
`rx_too_long`), never truncated. Transmit takes ownership; a full ring fails with
`no_buffer_space`. Used entries naming slots that are not in flight are ignored and counted
(`bad_used`).

Cancellation: a canceled receive completes with `canceled` at the next `poll()`, its lease
returned to the caller. A disk request cannot be withdrawn: `cancel` only marks it, and it
completes normally.

`disk` and `card` take their rings from the page heap at `start()` and give them back at
`shutdown()`; the card's receive buffers come from the caller's pool. The drivers below
them allocate nothing: DMA memory for the rings (`memory_needed(queue_size)`) and the
receive pool are supplied by the caller.

### Errors

`disk::start` and `card::start` throw, with the text of a `disk_error`, `card_error`,
`blk_init_error` or `init_error`, and leave the object as before its first start (strong,
but that a device which ran is off):

- `io_failure`: `not_connected` (no place, nobody at it, or it left the machine),
  `timed_out` (it does not react), `io_failure` (its description cannot be read).
- `invalid_argument` (`unsupported`): a device that cannot be used, or that has no
  interrupts though a line was given.
- `out_of_space` (`no_space`): no memory for the rings, or no receive buffer.

`disk::find_medium` gives the same codes as values, since a program calls it in a loop.
The operations of the two throw as those of `timed_disk` and `net_device`, below.

Network (`io::packet_device`'s comment, `vtr/io/packet.hpp`). A receive throws from its
awaiter's `await_resume`, never from `poll()`, `link_changed()` or `shutdown()` (all
`noexcept`), with the caller's lease back in its pool first; `try_transmit` and
`try_transmit_segmented` throw before taking the frame, which goes back to its pool during
unwinding.

- `io_failure` (`io_failure`): every receive and transmit once the device set
  DEVICE_NEEDS_RESET and `link_changed()` stopped it (with several pairs, each pair at its
  core's next poll), a later `shutdown()` included; and a receive that found only used
  entries the driver had to drop (forged ids or lengths: nothing left to deliver).
- `state_conflict` (`closed`): after `shutdown()`, and on a pair that was not started or
  is past the negotiated count.
- `invalid_argument` (`invalid_argument`): a frame that is empty or longer than the MTU
  and header, 4 bytes more with a VLAN tag (`io::frame_fits`); for
  `try_transmit_segmented`, a segment size of 0 or past 65,535, a frame past
  `max_segmented_frame`, one that is not IPv4 or IPv6 TCP the device can cut, and CWR.

Values: a received frame's size; `canceled`; `message_too_long` for a frame longer than a
caller's lease too small to post (dropped: the peer chose its length); `no_buffer_space`
from `try_transmit` for a full ring or a lease the DMA domain cannot map. The callers'
conversion boundary is netstack's `attach_device` and receive loops
(`libraries/net/netstack`, README, Errors).

Disk (`io::block_device`'s comment). Read, write and flush throw from the awaiter's
`await_resume`, never from `poll()`, `check_device()` or `shutdown()` (all `noexcept`),
with the lease back in its pool first: `io_failure` for IOERR, a bad status byte, a short
used length and DEVICE_NEEDS_RESET; `invalid_argument` (`unsupported`) for UNSUPP;
`invalid_argument` (`invalid_argument`) for a request the checks refuse; `state_conflict`
(`read_only`) for a write to an RO device and (`closed`) after `shutdown()`. A failed
request leaves the device serving the next one. A `timed_disk` adds `io_failure`
(`timed_out`) for all that are out when one reaches the limit; it is off then. Values: the
bytes moved, `canceled`, and `no_buffer_space` for a full queue or a lease the DMA domain
cannot map (the caller waits for a completion). `virtio::legacy::blk_device` is the
conversion boundary for FAT and the partition reader.

The drivers' own `init()` and `net_queue::start()` are not converted (phase 13j's E9):
they return `std::expected`, with `init_error` or `blk_init_error`.

## Limits and frames

- `MaxPairs` (at most 64) receive and transmit queue pairs. Over PCI, the transport's
  `Queues` (`basic_pci_transport<Queues>`; `pci_transport` is 3, one pair and the control
  queue) bounds the queues set up, so a multiqueue composition names
  `basic_pci_transport<2 * MaxPairs + 1>`; a queue past it fails `setup_queue`.
- Each network queue has up to 256 descriptors (`max_queue`; a power of two, smaller if
  the device offers less), the disk's up to 1024 (`blk_max_queue`).
- Frames up to 1514 bytes without the virtio header (`max_frame`; no jumbo frames), and
  frames for the device to segment up to `max_segmented_frame` (14 + 65535).
- The reset wait is bounded (`reset_polls`, one million reads). The MAC is read at most
  100 times while the configuration generation changes (`config_read_attempts`, then
  `init_error::config_unstable`).
- A request to a `blk_device` has no time limit: the caller bounds its wait and ends it
  with `shutdown()`. `timed_disk` and `disk` have one.
- `disk` has 32 requests at a time over 128 descriptors, `card` 256 descriptors each way.
- Operations are awaiters and take no frames. The one coroutine is `disk::find_medium`.

## Known hazards

- **DMA coherency is required** (decision 0018; `static_assert` on the domain's
  `coherent`). Rings are shared with the device for as long as it runs, by ordinary stores
  and `hal/barrier`'s barriers (decision 0095); a non-coherent domain would need uncached
  memory for them, which nothing provides yet.
- **Parked receive buffers wait for the next poll.** When every receive buffer is parked
  (the domain refused them all), nothing interrupts: reception resumes at the next
  `poll()`, which another event (a timer, a send) must bring.
- **A disk that gives up tells nobody.** So it is with the drivers below `disk`:
  DEVICE_NEEDS_RESET on virtio-blk is seen only by `check_device()`. `disk` calls it when
  the disk's interrupt for a changed configuration comes, and once more within a second
  after the program last ran. `timed_disk` calls it once a second while requests are out;
  over a bare `blk_device` the composition does.
- **A device that is put back starts only where it was.** Nobody gives it
  addresses for its registers but the firmware at boot. `disk` and `card` restore those
  that they saw at their last start; at another place, or by another object, it is refused
  (`no_registers`).
- **Little-endian CPUs only.** Ring fields are stored in native order (checked at compile
  time).
- **A device that never resets is fatal at shutdown.** `init` fails cleanly with
  `reset_timeout`, but at `shutdown()` the driver panics, since the device may still write
  its buffers. One that has left the PCI bus is no such device: its status reads all ones
  at the end of the wait (`status::absent`), it does no DMA, and its buffers come back.
  During the wait all ones decide nothing: a function whose link was just reset reads so
  too, for a while, and then resets.
- **A stale duplicate used entry is taken as a fresh one.** A used entry naming a slot
  whose buffer was just posted again is accepted (`slot_of` checks that a buffer is in
  flight there; the used ring has no generation to tell a repeat from a fill), handing back
  the reposted buffer's unwritten bytes as a frame. Only a device breaking 2.7.8 does this;
  there is no way to detect it without VIRTIO_F_IN_ORDER.
- **A mergeable packet whose first entry is refused and whose parts come later** (a device
  breaking 5.1.6.4.2 as well) can still be misread: the driver drops the entries returned
  with the first, not ones that follow.
- **A forged virtio-blk used entry returns a lease early.** A used entry naming a request
  in flight before the device has finished it completes that request: it fails with
  `io_failure` (its status byte is still the driver's 0xFF), but its lease goes back to the
  caller and its triple is reused while the device may still write the buffer. Without an
  IOMMU the driver cannot fence the device off its memory; only a device breaking 2.7.8
  does this. Not reproducible with the simulated device, which runs each request when
  notified.

## Not supported

The legacy interface (a transitional device is driven through its modern one), virtio over
MMIO, packed virtqueues, indirect descriptors for receive chains, HOST_ECN and UFO,
receive coalescing (GUEST_TSO4/6), RSS and hash reports (steering is the host's: a
multiqueue tap keeps each flow on the queue the guest sent it from). For virtio-blk:
discard, write zeroes, secure erase, zoned devices, multiqueue (VIRTIO_BLK_F_MQ), GET_ID
and lifetime requests, a disk that grows while it runs (the new size is read at the next
start), the topology and geometry fields (only capacity, size_max, seg_max and blk_size
are read), and writeback-mode switching (CONFIG_WCE is not negotiated: the cache is
assumed volatile and every flush is sent).

## Verification

- `virtio_test` against a simulated card (`tests/sim_device.hpp`): negotiation, the packet
  contract, ring wrap, hostile used ids, every feature above and several queue pairs; and
  `tests/virtio_pci_test.cpp`, what a device's capabilities may say.
- `virtio_disk_test`, `virtio_card_test` and `virtio_memory_test` on `sim_pc`: the shared
  contracts, each way in which a start fails with nothing kept, and devices that go
  silent, give up or leave.
- `virtio_blk_test` against `vtr/virtio/testing/sim_blk_device.hpp`: the shared block
  contract in several geometries, FUA, error statuses, forged used entries, abandoned
  requests, shutdown in flight, DEVICE_NEEDS_RESET, a read-only device, init refusals.
  `virtio_timed_disk_test`: the same contract, and each way in which a disk stops.
- `virtio_used_ring_fuzz` and `virtio_blk_fuzz`: the device's answers from the fuzzer;
  `virtio_pci_fuzz`: its configuration space, then every access to what the probe found.
- QEMU: `m1_uefi` (with a link flap through the monitor), `storage_demo_uefi`, and the
  usage guide's own images in `guides_virtio_qemu`.

Per-test evidence is in `tests/README.md`; the mutation specs are in
`tests/mutations.json`.

## Benchmarks

Bursts of 1514-byte frames, then one `poll()` (2026-12-23, AMD Ryzen 9 5950X under WSL2,
clang 20 optimized, pinned to CPU 8, median of 5 runs, three times and the median of those,
load average 0.3 to 0.5). The model's device either handles each notification before it
returns, or is busy until the burst is out:

| ns for each frame, burst of | 1 | 8 | 64 |
|---|---|---|---|
| sent, device busy | 142.4 | 129.8 | 124.7 |
| sent, device at once | | | 134.0 |
| received | 230.2 | 227.3 | 218.7 |

| Notifications for each burst of | 1 | 8 | 64 |
|---|---|---|---|
| sent, device busy | 1 | 1 | 1 |
| sent, device at once | 1 | 8 | 64 |
| received | 0 | 0 | 0 |

A notification is a function call here and a VM exit in an image. QEMU is near the busy
device (the same day, KVM nested under Hyper-V, exits from QEMU's `info stats vcpu`): an
answer of three frames had 1.00 notifications with one connection and 0.05 with 24, and a
long stream without segmentation one for every 9.5 frames.

A request to the disk, one at a time (`virtio_blk_bench`, 2026-12-25, the same machine and
compiler, not pinned, fastest of 5 runs, load average 0.83 to 0.97). The simulated
device's copy is in it, and `timed_disk`'s clock stands still, so reading a real one is
not:

| ns for each 4 KiB | read | write |
|---|---|---|
| `blk_device` | 178.6 | 207.2 |
| `timed_disk` | 186.2 | 204.6 |

The limit made the read 7.6 ns slower and the write 2.6 ns faster, so its cost is a few
nanoseconds at most; one run does not show it closer.

The measurements of each feature, and the first ones, are in `tests/README.md`
("Measurements").
