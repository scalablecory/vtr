# virtio tests

The evidence behind the Verification summary in `../README.md`. The mutations are
in `mutations.json` (`tools/mutate.py --spec hal/virtio/tests/mutations.json`).

## virtio_test (virtio-net)

`tests/virtio_test.cpp` against a simulated device model (`tests/sim_device.hpp`, which is
`include/vtr/virtio/testing/sim_net_model.hpp` and netstack's segmentation):

- initialization and negotiation failures, the packet contract, ring wraparound with
  out-of-order completion, hostile used ids, backpressure, small receive buffers,
  shutdown;
- event-index interrupt and notification counts against the flag scheme;
- transmit checksum completion (the model computes it as a device would) and the receive
  verdict per frame; link state with and without STATUS;
- mergeable buffers and indirect tables: the ring's capacity with each on and off (and
  the packet contract with both off), a frame spread over two and three buffers (the
  model's `rx_buffer_limit`), headers stripped, a forged `num_buffers` (0, past the
  returned entries, a part naming no buffer or longer than its buffer, a used index
  skewed past the ring), a refused first entry whose parts read as headers ("a mergeable
  packet whose first entry is refused drops its parts too"), non-head ids refused, every
  buffer back in its pool, the indirect tables within `memory_needed`, and the model's
  own checks (nested tables, NEXT beside INDIRECT, a table length not a multiple of 16);
- several pairs: negotiation, the control command (taken, refused, never answered),
  `max_pairs` below the device's ("max_pairs caps the pairs the device enables"), a
  `max_virtqueue_pairs` of 0, 0x8000 and above ("driven as one pair without MQ"),
  per-pair vectors, per-pair receive and transmit, a pair started late (the model, like
  QEMU, waits for the notification), shutdown into every pair's pool, and the packet
  contract on one pair of four.

`netstack_ipv4_test` covers the stack side of both checksum directions.

`tests/virtio_pci_test.cpp` (in `virtio_test`): the PCI transport against a capability
list that loops, an MSI-X table that ends past its BAR, and structures at offsets VIRTIO
1.2 forbids: the common and device configurations off a multiple of 4, the notification
structure at an odd offset or with a bad multiplier (each refused), the ISR byte anywhere
(taken), an aligned structure after or before a misplaced one of its type (taken), and
misplaced structures of types the driver does not use (ignored). One transport on two
functions: the second's registers are the ones used, a refused second leaves none, and a
probe under a queue panics. `tests/virtio_reinit_test.cpp` (in `virtio_test`) and
`virtio_blk_test` also call `init` on a running driver, and on one of several pairs that a
device's failure had stopped, and shut down a device that has left the bus. A function
that is there and does not reset, one that has left and one that is only slow to come back
are three registers pages of `tests/deaf_page.hpp`, which loses the driver's writes
(x86-64 only). `net_config::valid()` and `blk_config::valid()` are checked at the last
value inside each limit and the first outside, here and in `virtio_blk_test`.

## virtio_blk_test (virtio-blk)

`tests/blk_test.cpp` against a simulated device
(`include/vtr/virtio/testing/sim_blk_device.hpp`): negotiation
and geometry, the shared block contract (`io/testing/block_contract.hpp`) with a
write-back cache and again with 4 KiB blocks, write-through and a small queue,
LBA-to-sector translation, FUA as a write then a flush, the device's error statuses, a
short used length, used entries naming no request, completions in reverse order, an
abandoned request keeping its buffer until the device answers, a full queue and a refused
DMA mapping, shutdown with requests in flight, a program that starts the driver again when
the shutdown wakes it, DEVICE_NEEDS_RESET, a read-only device, initialization failures, a
`size_max` below the block size and a `seg_max` of 0 refused at init (the model reports
any segment over `size_max` or past `seg_max`), and 32-bit PCI configuration reads.

## virtio_timed_disk_test

`tests/virtio_timed_disk_test.cpp`, on the same simulated disk with a clock that is only a
number: the block contract; a disk that never answers, whose requests all end at the limit
of the oldest; one request that is lost among others that are answered; limits below a
second and between two looks; a durable write whose flush gets no answer; a disk that
gives up, and one that leaves the bus; 40 starts after a limit; a shutdown; and for how
long the processor may sleep, with an interrupt and without.

## virtio_disk_test and virtio_card_test

`tests/virtio_disk_test.cpp` (18 cases) and `tests/virtio_card_test.cpp` (9 cases), on
`sim_pc`, whose devices are in PCI slots, interrupt by programmed messages, and record a
bus that is given to a device before its reset. The shared block and packet contracts; the
start's failures one by one, each with no page and no buffer kept and the bus taken away;
devices that are silent, give up with and without requests, are pulled out and put back,
or whose interrupt line is broken; `find_medium`; and the flush that fails once after
writes that may be lost. `tests/virtio_memory_test.cpp` (2 cases): a start without a page,
and 2000 starts, refused ones among them, from a page heap that gets no more.

## Fuzz targets

`virtio_used_ring_fuzz` drives the used ring; `virtio_blk_fuzz` drives the block device's
answers with the fuzzer's bytes. `virtio_pci_fuzz` takes the function's configuration space
and its BAR's contents, probes, and makes every access the drivers make: none may leave the
BAR (ASan, so in the linux-asan replay and linux-fuzz) or be unaligned (the target's own
check: UBSan skips volatile accesses).

## QEMU

- `m1_uefi`: the acceptance test, which also takes the link down and up through the QEMU
  monitor and requires the image to report both, confirm its lease with the DHCP server
  and serve again.
- `storage_demo_uefi` (`examples/storage-demo`): the block driver against QEMU's
  virtio-blk-pci.
- `guides_virtio_qemu` (`platforms/x86_64-uefi`): the usage guide's image code: two starts
  counted on a marked disk, with the unmarked boot disk left alone, and an address from
  the DHCP server of QEMU's user network.

## Measurements

The latest are in `../README.md` ("Benchmarks"). Those below are from an Intel Core
i7-4810MQ (2.8 GHz, 8 hardware threads).

### Segmentation offload

2026-12-11 (`ab.py run`, best of 3 x 10 s, the uefi test image under KVM with QEMU's TAP
backend, load 2.4 to 2.7; the "off" run removed `use_segmentation` for the run only):

| Measure | without segmentation | with (`use_segmentation`) |
|---|---|---|
| chargen (guest to host), MB/s | 379.5 | 441.1 (+16%) |
| discard (host to guest), MB/s | 344.8 | 345.5 |
| wrk 1 / 8 / 24 connections, req/s | 24937 / 124467 / 170274 | 25492 / 118008 / 165036 |

Requests are small responses, never a burst: their differences are run-to-run noise at
this load. With the stack's 16 KiB send buffer a frame holds at most 11 segments;
`interop_uefi` checks the frames are used and the data arrives intact through netem's
loss, reordering and corruption.

### Ring capacity

2026-12-11 (`tools/perf/ab.py run NAME --only uefi --repeat 3`, best of 3 x 10 s, the uefi
composition under KVM with QEMU's TAP backend, 1-minute load 2.9 to 3.7 from other
sessions; the off runs set both `net_config` flags false in the composition's virtio
bring-up for the run only):

| Measure | both off (128 + 128 frames) | MRG_RXBUF only | INDIRECT_DESC only | both on (256 + 256) |
|---|---|---|---|---|
| wrk 1 connection, req/s | 26067 | 24215 | 24954 | 24912 |
| wrk 8 connections, req/s | 128701 | 124212 | 115516 | 128189 |
| wrk 24 connections, req/s | 173255 | 171816 | 161366 | 174058 |
| chargen 64 MiB, MB/s | 372.6 | 370.1 | 364.7 | 373.3 |
| discard 64 MiB, MB/s | 339.9 | 338.7 | 336.7 | 337.6 |

Every difference is within run-to-run noise. The bulk transfers are not limited by ring
capacity on this host: QEMU's TAP backend and the stack's windows are. Both features stay
on by default because they cost nothing measurable here, double what a burst can queue
before frames are dropped (256 receive buffers instead of 128) or `try_transmit` refuses
(256 frames in flight), and are what segmentation offload builds on (a GSO frame needs more
than one 2048-byte buffer, and its header-plus-frame chain one ring slot).

### Micro-benchmarks

`virtio_bench`, 2026-12-07, not pinned, clang 20 optimized (linux-clang), fastest of 5 runs
at a 1-minute load average of 4.2 to 6.6 (the machine is shared). Reproduce with
`tools/bench/collect.py virtio_bench`.

| Benchmark | ns/op |
|---|---|
| receive a 64-byte frame | 137 |
| receive a 1514-byte frame | 192 |
| transmit a 64-byte frame and reclaim, event index | 85.6 |
| transmit a 64-byte frame and reclaim, no event index | 84.6 |

2026-12-11, the same compiler, fastest of 5 runs under the machine lock
(`tools/bench/collect.py --max-load 1.5`, 1-minute load 1.0 to 1.4). The machine ran the
same code about 2.5 times slower than on 2026-12-07, so the columns compare only with each
other: two-descriptor chains, then MRG_RXBUF and INDIRECT_DESC (the defaults), then both
off.

| Benchmark | before them, ns/op | both on, ns/op | both off, ns/op |
|---|---|---|---|
| receive a 64-byte frame | 313.0 | 387.2 | |
| receive a 1514-byte frame | 378.4 | 448.1 | 397.5 |
| transmit a 64-byte frame and reclaim, event index | 223.2 | 246.2 | 226.8 |
| transmit a 64-byte frame and reclaim, no event index | 223.2 | 246.0 | |

The benchmark includes the device model's work, which grew (it checks and follows indirect
tables, and walks each receive chain three times). A probe holding the buffer count equal
(`queue_size` 128 with MRG_RXBUF against 256 without, 128 buffers each) put the receive
difference at 7 ns of 47 for 1514-byte frames and 14 of 34 for 64-byte ones (410.0 against
403.3, 365.2 against 351.4 ns): the rest is the larger working set of 256 buffers cycling
through the cache, which a real device's DMA does not pay the same way. Transmit through an
indirect table costs about 20 ns here (a 32-byte table copy and the model's table walk).
