# virtio

Status: preview (0.4.0). Decision 0020.

Virtio 1.2 drivers, independent of any platform: they reach the device through the
`virtio::transport` concept and map buffers through the device's `machine::dma_domain`
([decision 0039](../../design/decisions/0039-typed-addresses-and-dma-domains.md)):
each lease with the direction of its transfer, mapped when posted and unmapped when the
device gives it back; the ring memory once at init, unmapped after the reset. A mapping
the domain refuses is a counted resource failure (`net_stats::dma_map_failures`): a send
fails with `no_buffer_space`, a receive buffer waits unposted until a later `poll()`,
and init fails with `no_memory` if the rings are unreachable. `pci_transport::probe`
translates BARs through a `pci::host_bridge` before mapping them.

- `vtr/virtio/transport.hpp`: the transport concept, status and feature bits.
- `vtr/virtio/pci_transport.hpp`: modern virtio-pci (vendor capabilities, MMIO common,
  notify, ISR and device config; MSI-X table programming).
- `vtr/virtio/virtqueue.hpp`: split virtqueue, driver side.
- `vtr/virtio/net.hpp`: `virtio::net_device<Transport, Dma, MaxPairs = 1>`. With one
  pair it is itself an `io::packet_device` and `io::event_source`; with more
  (VIRTIO_NET_F_MQ, decision 0037), `queue(i)` is pair i's `net_queue`, which is both,
  for the core that owns it.
- `vtr/virtio/blk.hpp`: `virtio::blk_device<Transport, Dma, QueueDepth = 32>`, an
  `io::block_device` and `io::event_source` (decision 0051; see "virtio-blk" below). It
  needs a transport with 32-bit configuration reads (`wide_config_transport`).

Example: `examples/virtio_example.cpp` (the driver over the test device model).

Untrusted input: what the device writes (used-ring ids and lengths, received frames, configuration), fuzzed by its own target (`virtio_used_ring_fuzz`)
Footprint gate: `virtio_footprint`, `m1_footprint_uefi`

## Files

Header-only.

- `include/vtr/virtio/transport.hpp`: the `transport` and `wide_config_transport`
  concepts, how a driver reaches its device's registers (PCI, or the device model in
  tests).
- `include/vtr/virtio/pci_transport.hpp`: `pci_transport`, the modern PCI interface:
  capabilities, BAR mapping and MSI-X programming.
- `include/vtr/virtio/virtqueue.hpp`: `split_queue`, the driver side of a split
  virtqueue in caller-supplied DMA memory (little-endian CPUs only).
- `include/vtr/virtio/net.hpp`: `net_device` and its per-queue-pair `net_queue`
  (`io::packet_device`), with `net_config`, `net_stats` and `init_error`.
- `include/vtr/virtio/blk.hpp`: `blk_device` (`io::block_device`), with `blk_config`,
  `blk_stats` and `blk_init_error`.

## Ownership and lifetime
Every lease posted to the device stays owned by the driver until the used ring returns it,
or until `shutdown()` (also the destructor) resets the device and then releases it. The reset
wait is bounded: a device that never finishes resetting fails `init` with `reset_timeout`,
and at shutdown it is fatal (a panic), since its buffers may still be written. Receive
swaps the caller's empty lease into the ring for the filled one, whose active region is
the Ethernet frame (with mergeable receive buffers it starts 12 bytes in, after the
header the device wrote); a caller buffer too small to post (`rx_buffer_bytes()`) gets a
copy, and a frame that does not fit it completes with `message_too_long` (counted in
`rx_too_long`), never truncated. A packet spread over several mergeable buffers is copied
into the caller's lease, and each buffer it used is posted again. Transmit takes ownership;
a full ring fails with `no_buffer_space`. Used entries naming slots that are not in flight
are ignored and counted (`bad_used`).

## Cancellation
A canceled receive completes with `error::canceled` at the next `poll()`; its lease is
returned to the caller.

## Features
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
  the device returned is read. A packet whose first entry is refused (an id naming no
  buffer in flight, or a length past its buffer) leaves its count unknown, and its other
  parts, read as packets, would hand frame bytes on as headers (review P9D-6): every
  entry the device has returned is then dropped and reposted (`rx_discarded`), since the
  packet ends among them (5.1.6.4.2). Frames still never exceed 1514 bytes (no
  GUEST_TSO), so QEMU puts each in one buffer.
- `VIRTIO_NET_F_HOST_TSO4` and `HOST_TSO6` (`net_config::segmentation_offload`),
  accepted together and only with CSUM (5.1.3.1): `capabilities()` reports
  `tso_max_frame` (14 + 65535), and `try_transmit_segmented(lease, segment_size)` (the
  `io::segmenting_packet_device` concept) sends an IPv4 or IPv6 TCP frame of several
  segments, its checksum field the pseudo-header sum over the whole length, with
  NEEDS_CSUM, gso_type TCPV4 or TCPV6, hdr_len the headers through TCP's and gso_size
  the segment size (5.1.6.2.1); the device cuts it (`tx_segmented`). Refused
  (`invalid_argument`) for anything else: not TCP, IPv6 extension headers, an IPv4
  fragment, no payload, and a frame carrying CWR, whose ECN bit would need HOST_ECN (the
  TCP sender never puts that segment in a burst). The netstack uses it through
  `stack::use_segmentation(large_pool)`; the UEFI test image does, for its bulk
  services. Measured below.
- `VIRTIO_F_INDIRECT_DESC` (`net_config::indirect_desc`): a transmit chain (header and
  frame) is a two-entry indirect table in the driver's DMA area (48 bytes per slot,
  table then header, counted in `memory_needed`), so it takes one ring slot and a queue
  of n descriptors has n frames in flight instead of n / 2. Receive chains do not use
  it: with MRG_RXBUF they are one descriptor already, and without it (a device that does
  not offer it, or `mergeable_rx = false`) they stay two direct descriptors, so the
  device reads no table per received frame and the receive side keeps one layout per
  feature. Composition pools grow with the ring: the UEFI image posts 256 receive
  buffers from a pool of 384.
- `VIRTIO_NET_F_STATUS`: `link_up()`, and `link_changed()` to call on the config-change
  interrupt (`net_config::config_vector`). The UEFI web app forwards it to DHCP (lease
  confirmed by INIT-REBOOT on return) and mDNS (probe and announce again).
- `DEVICE_NEEDS_RESET`: `link_changed()` also reads the device status. A device that set
  the bit is reset and stopped: its buffers are released after the reset, the link is
  reported down, a waiting receive fails with `closed` (and gets its lease back), and
  `stats().needs_reset` counts it. Initializing it again is the composition's choice.
  The netstack's `receive_loop` ends on `closed` (before 2026-12-08 it retried at once,
  forever, and hung the core: `netstack_test` "a receive loop ends when its device is
  closed").

Configuration fields are read at their own width and the MAC under an unchanged
configuration generation; MSI-X vectors outside the table, or ones the device does not
take, fail `init` with `init_error::vector_rejected`; the queue size is rounded down to a
power of two. Requirement-level status: `research/protocols/compliance/virtio-1.2.md`.

## Locality and concurrency
One core per queue pair. With `MaxPairs > 1`, `init` (core 0) negotiates CTRL_VQ and MQ,
uses the smallest of the device's `max_virtqueue_pairs`, `MaxPairs` and
`net_config::max_pairs` (give it the cores that will start pairs: the device spreads
flows over every pair it enables, and one no core starts has no receive buffers, so its
flows were lost, review P9D-1; 1 negotiates no MQ at all), sets that pair count through
the control queue (a bounded wait,
`control_poll_attempts`; a refusal leaves one pair, counted in
`stats().control_rejected`) and starts pair 0; each other core starts its own pair
with `queue(i).start(pool)` from its own pool, and then alone uses that `net_queue`:
nothing in it is shared, so it takes no atomics. Pair i's receive interrupts use
MSI-X entry `rx_vector + i`. `link_changed` and `shutdown` are core 0's; `shutdown`
releases every pair's buffers into their pools, so it runs after the other cores have
stopped. A `DEVICE_NEEDS_RESET` seen by `link_changed` while they run resets the device,
releases pair 0 and sets an atomic stop flag (the one atomic, several pairs only); each
other pair releases its own buffers at its core's next `poll` ("each releasing its
own"). With one pair there is no control queue (its state is an empty member,
checked by `virtio_test`). `max_virtqueue_pairs` is read before FEATURES_OK (3.1.1
allows reading the configuration then); a value outside 1 to 0x7fff is not taken and the
device is driven without MQ, as one pair: 0 and values past 0x8000 break 5.1.4.2, and
0x8000, which 5.1.4.2 allows, puts the control queue at index 0x10000, which no 16-bit
queue index can name (it wrapped onto queue 0 before review P9D-2; decided by Claude
under the owner's delegation, 2026-12-11: one working pair rather than a refused
device). Interrupts (MSI-X entry `rx_vector`, and `config_vector` for link changes)
only need to wake the core; the run loop polls the driver. Transmit interrupts are
suppressed.

## Allocation
None. DMA memory for the rings (`memory_needed(queue_size)`) and the receive pool are
supplied by the caller.

Fixed limits: `MaxPairs` (at most 64) receive and transmit queue pairs; over PCI, the
transport's `Queues` (`basic_pci_transport<Queues>`; `pci_transport` is 3, one pair and the
control queue) bounds the queues set up, so a multiqueue composition names
`basic_pci_transport<2 * MaxPairs + 1>` (a queue past it fails `setup_queue`); each queue
of up to 256 descriptors
(`max_queue`; a power of two, smaller if the device offers less); frames up to 1514
bytes without the virtio header (`max_frame`; no jumbo frames), and frames for the device
to segment up to `max_segmented_frame` (14 + 65535);
a bounded reset wait (`reset_polls`, one million reads); the MAC read at most 100 times
while the configuration generation changes (`config_read_attempts`, then
`init_error::config_unstable`). No coroutines: operations are
awaiters and take no frames.

## Known hazards
- **DMA coherency is required** (decision 0018; `static_assert` on the domain's
  `coherent`). Rings are shared with the device for as long as it runs, by ordinary
  stores and `hal/barrier`'s barriers (decision 0095); a non-coherent domain would clean and invalidate the buffers, but
  the rings would need uncached memory, which nothing provides yet.
- **Parked receive buffers wait for the next poll.** When every receive buffer is parked
  (the domain refused them all), nothing interrupts: reception resumes at the next
  `poll()`, which another event (a timer, a send) must bring.
- **Little-endian CPUs only.** Ring fields are stored in native order (checked at compile
  time).
- **A device that never resets is fatal at shutdown.** `init` fails cleanly, but at
  `shutdown()` the driver panics, since the device may still write its buffers.
- **A stale duplicate used entry is taken as a fresh one.** A used entry naming a slot
  whose buffer was just posted again is accepted (`slot_of` checks that a buffer is in
  flight there; the used ring has no generation to tell a repeat from a fill), handing
  back the reposted buffer's unwritten bytes as a frame. Only a device breaking 2.7.8
  does this; there is no way to detect it without VIRTIO_F_IN_ORDER (review P9D-6).
- **A mergeable packet whose first entry is refused and whose parts come later** (a
  device breaking 5.1.6.4.2 as well) can still be misread: the driver drops the entries
  returned with the first, not ones that follow.
- **A forged virtio-blk used entry returns a lease early** (review P12S-35). A used
  entry naming a request in flight before the device has finished it completes that
  request: it fails with `io_failure` (its status byte is still the driver's 0xFF), but
  its lease goes back to the caller and its triple is reused while the device may still
  write the buffer. Without an IOMMU the driver cannot fence the device off its memory;
  only a device breaking 2.7.8 does this. Not reproducible with the simulated device,
  which runs each request when notified.

## Not supported
Legacy/transitional interface, packed virtqueues, indirect descriptors for receive
chains (above), HOST_ECN and UFO, receive coalescing (GUEST_TSO4/6), RSS and hash
reports (steering is the host's: a multiqueue tap keeps each flow on the queue the
guest sent it from). For virtio-blk: discard, write zeroes, secure erase, zoned
devices, multiqueue (VIRTIO_BLK_F_MQ), GET_ID and lifetime requests, the topology and
geometry fields (only capacity, size_max, seg_max and blk_size are read), and
writeback-mode switching (CONFIG_WCE is not negotiated: the cache is assumed volatile
and every flush is sent).

## virtio-blk

VIRTIO 1.2 section 5.2. One request queue; each request is a three-descriptor chain
(header, the lease's data mapped through the DMA domain, the status byte) from a fixed
set of `QueueDepth` triples (`queue_size / 3` at most); the header and status live in
memory the driver takes at init (`memory_needed`). Features accepted: SIZE_MAX (bounds
the transfer limit; one below the block size fails init with `bad_geometry`, since a
request's one data segment would break it), SEG_MAX (a request has one data segment; a
`seg_max` of 0 fails init with `bad_geometry`), RO (writes fail with `unsupported`), BLK_SIZE (the
logical block size; one not a power of two from 512 to 64 KiB falls back to 512),
FLUSH (without it the device has no volatile cache: flush completes at once, and FUA is
a plain write), VERSION_1 and EVENT_IDX. Sectors are always 512
bytes on the wire: LBAs are scaled by the block size. A FUA write is the write followed
by a flush on the same triple (virtio-blk has no FUA bit), completed when the flush is.
Configuration is read with the generation loop (bounded; a device whose generation never
settles fails init).

The device's answers are untrusted: a used length shorter than the status byte (or, for
a read, the data plus status) and a status other than OK (IOERR is `io_failure`, UNSUPP
`unsupported`) fail that request alone, with the lease returned; a used id that is not
the head of a triple in flight is counted (`bad_used`) and ignored. NEEDS_RESET
(`check_device()`) and `shutdown()` reset the device first, then fail every request in
flight (`io_failure`, `closed`) and resume their waiters. Cancellation is not supported
by the device: `cancel` only marks the request, which completes normally.

GUEST_TSO is not adopted (decided by Claude under the owner's delegation, 2026-12-11):
the device would hand the guest coalesced frames of up to 64 KiB, which every receive
lease the stack swaps in or copies into would then have to hold, against the fixed
2 KiB receive pools of the M1 profile; the upload path (discard) runs at the same rate
as the download with segmentation, so it is not the limit worth that memory.

Segmentation offload, measured 2026-12-11 (`ab.py run`, best of 3 x 10 s, the uefi test
image under KVM with QEMU's TAP backend, Intel Core i7-4810MQ, load 2.4 to 2.7; the
"off" run removed `use_segmentation` for the run only):

| Measure | without segmentation | with (`use_segmentation`) |
|---|---|---|
| chargen (guest to host), MB/s | 379.5 | 441.1 (+16%) |
| discard (host to guest), MB/s | 344.8 | 345.5 |
| wrk 1 / 8 / 24 connections, req/s | 24937 / 124467 / 170274 | 25492 / 118008 / 165036 |

Requests are small responses, never a burst: their differences are run-to-run noise at
this load. With the stack's 16 KiB send buffer a frame holds at most 11 segments;
`interop_uefi` checks the frames are used and the data arrives intact through netem's
loss, reordering and corruption.

Ring capacity, measured 2026-12-11 (`tools/perf/ab.py run NAME --only uefi --repeat 3`,
best of 3 x 10 s, the uefi composition under KVM with QEMU's TAP backend, Intel Core
i7-4810MQ, 1-minute load 2.9 to 3.7 from other sessions; the off runs set both
`net_config` flags false in `examples/web-app/uefi.cpp` for the run only):

| Measure | both off (128 + 128 frames) | MRG_RXBUF only | INDIRECT_DESC only | both on (256 + 256) |
|---|---|---|---|---|
| wrk 1 connection, req/s | 26067 | 24215 | 24954 | 24912 |
| wrk 8 connections, req/s | 128701 | 124212 | 115516 | 128189 |
| wrk 24 connections, req/s | 173255 | 171816 | 161366 | 174058 |
| chargen 64 MiB, MB/s | 372.6 | 370.1 | 364.7 | 373.3 |
| discard 64 MiB, MB/s | 339.9 | 338.7 | 336.7 | 337.6 |

Every difference is within run-to-run noise (an earlier single run of "both on" at load
8 gave 3434 and 11364 req/s for wrk 1 and 8; repeated at load 3 it is the column
above). As on 2026-12-08, when halving the rings to 64 frames left chargen and discard
within 1%, the bulk transfers are not limited by ring capacity on this host: QEMU's TAP
backend and the stack's windows are. Both features stay on by default because they
cost nothing measurable here, double what a burst can queue before frames are dropped
(256 receive buffers instead of 128) or `try_transmit` refuses (256 frames in flight),
and are what segmentation offload builds on (a GSO frame needs more than one 2048-byte
buffer, and its header-plus-frame chain one ring slot).

## Verification
Mutation specs: `tests/mutations.json` (`tools/mutate.py --spec`; the DMA barriers).
`tests/virtio_test.cpp` against a simulated device model (`tests/sim_device.hpp`):
initialization and negotiation failures, the packet contract, ring wraparound with
out-of-order completion, hostile used ids, backpressure, small receive buffers, shutdown;
event-index interrupt and notification counts against the flag scheme; transmit checksum
completion (the model computes it as a device would) and the receive verdict per frame;
link state with and without STATUS; mergeable buffers and indirect tables: the ring's
capacity with each on and off (and the packet contract with both off), a frame spread
over two and three buffers (the model's `rx_buffer_limit`), headers stripped, a forged
`num_buffers` (0, past the returned entries, a part naming no buffer or longer than
its buffer, a used index skewed past the ring), a refused first entry whose parts read as
headers ("a mergeable packet whose first entry is refused drops its parts too"), non-head ids refused, every buffer back
in its pool, the indirect tables within `memory_needed`, and the model's own checks
(nested tables, NEXT beside INDIRECT, a table length not a multiple of 16); several pairs: negotiation, the control command
(taken, refused, never answered), `max_pairs` below the device's ("max_pairs caps the
pairs the device enables"), a `max_virtqueue_pairs` of 0, 0x8000 and above ("driven as
one pair without MQ"), per-pair vectors, per-pair receive and transmit,
a pair started late (the model, like QEMU, waits for the notification), shutdown into
every pair's pool, and the packet contract on one pair of four. `netstack_ipv4_test` covers the stack side of both
checksum directions. On QEMU: the `m1_uefi` acceptance test, which also takes the link
down and up through the QEMU monitor and requires the image to report both, confirm its
lease with the DHCP server and serve again.

virtio-blk: `virtio_blk_test` against a simulated device (`tests/sim_blk_device.hpp`):
negotiation and geometry, the shared block contract (`io/testing/block_contract.hpp`)
with a write-back cache and again with 4 KiB blocks, write-through and a small queue,
LBA-to-sector translation, FUA as a write then a flush, the device's error statuses, a
short used length, used entries naming no request, completions in reverse order, an
abandoned request keeping its buffer until the device answers, a full queue and a refused
DMA mapping, shutdown with requests in flight, DEVICE_NEEDS_RESET, a read-only device,
initialization failures, a `size_max` below the block size and a `seg_max` of 0 refused
at init (P12S-25; the model reports any segment over `size_max` or past `seg_max`), and
32-bit PCI configuration reads. `virtio_blk_fuzz` drives
the device's answers with the fuzzer's bytes. On QEMU: `storage_demo_uefi` (`examples/storage-demo`), the driver against QEMU's
virtio-blk-pci.

## Benchmarks

2026-12-07, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads, not pinned), clang 20
optimized (linux-clang), fastest of 5 runs at a 1-minute load average of 4.2 to 6.6 (the
machine is shared). Reproduce with `tools/bench/collect.py virtio_bench`.

| Benchmark | ns/op |
|---|---|
| receive a 64-byte frame | 137 |
| receive a 1514-byte frame | 192 |
| transmit a 64-byte frame and reclaim, event index | 85.6 |
| transmit a 64-byte frame and reclaim, no event index | 84.6 |

2026-12-11, the same machine and compiler, fastest of 5 runs under the machine lock
(`tools/bench/collect.py --max-load 1.5`, 1-minute load 1.0 to 1.4). The machine ran
the parent commit's benchmark about 2.5 times slower than on 2026-12-07, so the columns
compare only with each other: the parent commit (two-descriptor chains), then this one
with MRG_RXBUF and INDIRECT_DESC (the defaults) and with both off.

| Benchmark | parent, ns/op | both on, ns/op | both off, ns/op |
|---|---|---|---|
| receive a 64-byte frame | 313.0 | 387.2 | |
| receive a 1514-byte frame | 378.4 | 448.1 | 397.5 |
| transmit a 64-byte frame and reclaim, event index | 223.2 | 246.2 | 226.8 |
| transmit a 64-byte frame and reclaim, no event index | 223.2 | 246.0 | |

The benchmark includes the device model's work, which grew (it checks and follows
indirect tables, and walks each receive chain three times). A probe holding the
buffer count equal (`queue_size` 128 with MRG_RXBUF against 256 without, 128 buffers
each) put the receive difference at 7 ns of 47 for 1514-byte frames and 14 of 34 for
64-byte ones (410.0 against 403.3, 365.2 against 351.4 ns): the rest is the larger
working set of 256 buffers cycling through the cache, which a real device's DMA does
not pay the same way. Transmit through an indirect table costs about 20 ns here (a
32-byte table copy and the model's table walk).
