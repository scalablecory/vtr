# Changelog: virtio

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- Added: `has_room(frames)` of `net_device`, its pairs and `card`
  (`io::bounded_packet_device`): whether the next sends find a place in the ring, asked before
  a packet is made. It looks at what was sent since.
Usage guide unchanged: the network asks, and a program does not.
- `disk.hpp` and `card.hpp` (decision 0265): `disk` and `card`, a machine's disk and
  network card that start with one call on a `pci::host`, have their rings from the page
  heap, and say in words why they do not start. `is_disk` and `is_card` find them. A disk
  that gives up while nobody uses it is noticed, by its interrupt or within a second. The
  usage guide's programs are built on them. New hazard:
  "A device that is put back starts only where it was".
- `testing/sim_pc.hpp`: a simulated machine with virtio disks and cards, for a program's
  tests; the models of the two devices are public with it.
- `pci_transport::find`: `probe` for a device that may have been left running.
- Fixed: `find`, and `disk` and `card` with it, refused a device whose registers firmware
  had put between 8 and 64 GB, as it does on a processor with 39 address bits ("registers
  cannot be reached").
  Usage guide unchanged: the call is the same.
- `net_queue::receiving()` and `receive_ends()`: whether a receive waits, and whether the
  next poll ends it.
- `timed_disk::check()`: looks at the disk now.
- Fixed: a program that a completion woke, and that started the disk again at once, had
  requests of its new start ended by the rest of the old poll.
- `blk_device::medium_stays`, and `timed_disk`'s: its medium cannot be taken out, so a
  `fat::drive` takes it without `find_medium()` (decision 0262).
  Usage guide unchanged: a program sees no difference.
- `timed_disk.hpp` (decision 0246): `timed_disk`, a `blk_device` whose requests end after a
  time, 30 s unless `init` is told another, and within a second when the disk has given up
  or left the bus. A program that does not name it has none of it. The usage guide's
  programs use it, in the place of a guard of their own.
- `net_config::valid()` and `blk_config::valid()`: whether `init` takes the settings as they
  are written. It rounds a queue's size down otherwise, as before.
  Usage guide unchanged: it gives no size that is not valid.
- `describe` of an `init_error` and of a `blk_init_error`: why the device does not start, in
  words for the person who runs the program.
- Fixed: a program that a `blk_device`'s `shutdown()` woke and that called `init` at once
  had its new start undone by the rest of the shutdown. The driver's state is final before
  the first request is told.
- Fixed: `shutdown()` of a device that had left the PCI bus panicked. Its status reads all
  ones (`status::absent`) at the end of the wait, it does no DMA any more, and the buffers
  come back. `pci_transport::reset()` is still false then, and the transport may be probed
  again.
  Usage guide unchanged: it calls `shutdown()` as before, and says nothing of the two.
- A usage guide, [USAGE.md](USAGE.md), and its examples: a virtual machine that counts its
  starts on its disk, on the simulated disk and booted on QEMU, six disks that fail, a
  network card that gets an address, and a lamp switched by bare frames. They replace
  `virtio_example`, whose calls `virtio_test` covers. The README has the common sections,
  and names a hazard that was not written down: "A disk that gives up tells nobody".
- Fixed: `pci_transport::probe` of a second device on one object was true and kept the
  first one's registers, or its MSI-X table when the second had none, so a program that
  tried slot after slot drove the wrong device. Each probe now starts from nothing, a
  refused one leaves no device (`reset()` is then false), and one while a queue is set up
  panics. Its result is `[[nodiscard]]`, and `map_failures()` counts the last probe's.
- Fixed: `init` on a running `net_device` or `blk_device` forgot the device it had, which
  went on writing to buffers that were the caller's again. It shuts that one down first.
- Fixed: a `net_device` of several pairs that had stopped for DEVICE_NEEDS_RESET stayed
  stopped after a new `init` that succeeded.
- `virtio_bench`: bursts of 1, 8 and 64 frames each way, and the notifications for each.
- Fixed: a block read into a lease that holds bytes already is mapped both ways. A domain
  with bounce buffers lost those bytes.
- `pci_transport::probe` passes over a structure at an offset VIRTIO 1.2 forbids (the
  common and device configurations off a multiple of 4, the notification structure at an
  odd one) or with a `notify_off_multiplier` that is neither 0 nor a power of two from 2
  up, and is false when a device offers no usable one: such registers were accessed off
  their boundary, a fault on Arm. New fuzz target `virtio_pci_fuzz`.
- `pci_transport::probe` ends on a capability list that loops (it did not), and an MSI-X
  table that ends past its BAR, or lies in no memory BAR, is not mapped: the device is
  used without MSI-X, counted in `map_failures()`.
- `net.hpp` and `blk.hpp` keep the declarations and their contracts; the member
  functions' bodies moved, unchanged, into `detail/net_impl.hpp` and
  `detail/blk_impl.hpp`, which they include. No change in behaviour or API.
- 13j E8 Packet devices (decision 0096): `net_device` and `net_queue` throw their
  failures (`io::packet_failures`): after DEVICE_NEEDS_RESET `io_failure` (was `closed`),
  after `shutdown()` `state_conflict` (`closed`), a refused frame `invalid_argument` (an
  oversized one was `message_too_long`); `message_too_long` on receive stays a value. An
  802.1Q-tagged frame of the MTU (1518 bytes) is sent, no longer refused. The fuzzer
  catches the documented kinds. Tests: the packet contract's converted cases on one pair
  and on a pair of several; the fixture moved to `tests/net_fixture.hpp`.
- 13j E8 Block devices (decision 0096): `blk_device` throws its failures
  (`io::block_failures`); a write to an RO device is `state_conflict` (`read_only`), was
  `unsupported`. `legacy.hpp`'s `legacy::blk_device` keeps the old form. The blk fuzzer
  catches the documented kinds.
- DMA ordering through `hal/barrier` (decision 0095): the virtqueue's C++ fences, `dmb
  ish*` on AArch64, become `dma_wmb`/`dma_rmb`/`dma_mb` (outer-shareable); `publish`
  orders what was read of returned entries before reuse; the PCI transport's queue
  enable and kick come after a `dma_wmb`. The models check a barrier before each
  notification.
- virtio-blk (decision 0051): `blk_device`, an `io::block_device` passing the block
  contract over the test device model (`virtio_blk_test`); `wide_config_transport` and
  `pci_transport::config32`; the virtio-blk PCI device IDs.
- virtio-blk storage review fixes (2026-12-11, `plan/reviews/2026-12-11-p12-storage.md`,
  P12S-25): a `size_max` below the block size, or a `seg_max` of 0, fails init with
  `bad_geometry` instead of sending segments that break them. Known hazards, new
  (README): a forged virtio-blk used entry returns a lease early (P12S-35).
- Review fixes (2026-12-11, `plan/reviews/2026-12-11-p9-devices.md`):
  `net_config::max_pairs` caps the pairs the device enables at the cores that start them
  (P9D-1: a device with more pairs than cores lost the flows it put on the unstarted
  ones); a `max_virtqueue_pairs` outside 1 to 0x7fff is read before FEATURES_OK and not
  taken, the device driven as one pair without MQ (P9D-2: 0x8000 wrapped the control
  queue onto queue 0); a mergeable packet whose first used entry is refused drops every
  entry returned with it, counted in `net_stats::rx_discarded` (P9D-6: its parts were
  read as packets). The hostile-device fuzz target drives two pairs too, forged pair
  counts, `try_transmit_segmented`, per-pair start and DEVICE_NEEDS_RESET (P9D-9).
  Known hazards, new (README): a stale duplicate used entry is taken as a fresh one;
  a mergeable packet whose first entry is refused and whose parts come later.
- Segmentation offload (`VIRTIO_NET_F_HOST_TSO4` and `HOST_TSO6` together, with CSUM;
  `net_config::segmentation_offload`, on by default): `try_transmit_segmented` (an
  `io::segmenting_packet_device`), `capabilities().tso_max_frame`,
  `net_stats::tx_segmented`, `max_segmented_frame`. The test device model checks the
  GSO header against VIRTIO 1.2 5.1.6.2.1 and cuts the frame (netstack's
  `segment_tcp_frame`). Chargen from the UEFI test image is 16% faster.
- Mergeable receive buffers (`VIRTIO_NET_F_MRG_RXBUF`, `net_config::mergeable_rx`, on by
  default): a receive buffer is one descriptor with the header at its start, so a queue
  of n descriptors posts n buffers (was n / 2). The lease handed back has the header
  stripped (its active region starts 12 bytes in). A packet over several buffers is
  gathered into the caller's lease (`net_stats::rx_merged`) and every buffer reposted; a
  `num_buffers` of 0 or past the returned used entries is a device error (`bad_used`),
  dropped without reading past what the device returned. Breaking for compositions:
  receive buffers need `rx_buffer_bytes()` (1526) bytes, and twice as many are posted
  (the UEFI web app's receive pool is 384, the multiqueue echo's 384 per core, the
  simulated app's swap pool 256).
- Indirect descriptors (`VIRTIO_F_INDIRECT_DESC`, `net_config::indirect_desc`, on by
  default): a transmit chain is a two-entry table in the driver's DMA area and takes one
  ring slot, so n frames are in flight (was n / 2). `memory_needed` grows by 40 bytes per
  descriptor per pair. Receive chains do not use it (README).
- Measured (README): HTTP, chargen and discard on QEMU within noise with each feature on
  and off; `virtio_bench` gains two-descriptor-chain rows for comparison.
- `split_queue::used_count()`: used entries published and not popped, at most a queue's
  worth. `desc_indirect` and the feature bits `net_mrg_rxbuf` and `indirect_desc`.
- Test model: offers both features, spreads a frame over buffers of at most
  `rx_buffer_limit` bytes, forges `num_buffers` (`force_num_buffers`), follows indirect
  tables and flags nested ones, NEXT beside INDIRECT and lengths not a multiple of 16.
  The used-ring fuzz target covers mergeable packets (forged `num_buffers`, spread
  frames, piled-up forged entries) and every feature combination.

- Breaking: `pci_transport` is `basic_pci_transport<3>`; `basic_pci_transport<Queues>`
  keeps each queue's index and notify offset. It kept eight offsets indexed by `q & 7`, so
  a four-pair device's control queue (index 8) took queue 0's, and pair 0's receive kicks
  rang the control queue (M3 review M3A-1). A queue past `Queues` fails `setup_queue`.
  Tests: each queue's own doorbell past index 7; a device with more pairs than the driver
  uses, driven through its control queue at 2 * its pairs.
- Breaking (decision 0039): `net_device<T, Dma>` takes a `machine::dma_domain`. Leases
  are mapped with a direction (to_device to send, from_device to receive) and the ring
  memory once with `map_static`, unmapped after the reset. A map the domain refuses is
  counted (`net_stats::dma_map_failures`): a send fails with `no_buffer_space` and keeps
  its slot free, a receive buffer waits unposted until a later `poll()`, and init fails
  with `no_memory` when the rings cannot be mapped. `pci_transport::probe(dev, bridge,
  map)` translates each BAR range through the host bridge; one outside every window
  counts as a map failure. `transport::setup_queue` and `set_msix` take `dma_addr`s.
  Known hazards (README): DMA coherency is required (the rings need it, though leases
  could now be cleaned and invalidated); parked receive buffers wait for the next poll.
- Several queue pairs (decision 0037): `net_device<T, Dma, MaxPairs>` negotiates
  CTRL_VQ and MQ, sets the pair count through the control queue, and gives each core a
  `net_queue` (a packet device and event source) started from its own pool. The one-pair
  driver keeps its interface and has no control-queue state. `init_error` gains
  `control_timeout` and `bad_queue`; `net_stats` gains `control_rejected`.

- Each DMA mapping is unmapped when the device gives its buffer back (received frames,
  reclaimed transmits, shutdown and failure); an IOMMU or bounce-buffer mapper leaked one
  per transfer.
- `pci_transport::probe` treats a structure the mapper cannot map (nullptr) as absent,
  and leaves MSI-X disabled when its table cannot be mapped (`map_failures()`).

## 0.4.0 (2026-12-09, milestone M2)

- Preview: meets the [M2 definition](../../plan/milestones.md#m2-definition); the M1c definition still holds.
- Known hazards (README): DMA coherency is assumed; little-endian CPUs only; a device that never resets is fatal at shutdown.

- Moved to `hal/virtio` (decision 0025). `net_device` takes a `machine::dma_mapper` and refuses one whose `coherent` is false; `pci_transport::probe` takes a `machine::mmio_mapper`; `set_msix` also takes a `machine::msi_message`.

## 0.3.0 (2026-12-08, milestone M1c)

- Preview: meets the [M1c definition](../../plan/milestones.md#m1c-definition) (M1, hardened).

- The MAC is read at most `config_read_attempts` (100) times while the configuration generation changes; then `init` fails with `init_error::config_unstable` (it looped without a bound).

- `DEVICE_NEEDS_RESET` is watched (decision 0022, owner 2026-12-07). `link_changed()` reads it; the device is reset and stopped, its buffers are released, the link is reported down, and stat `needs_reset` counts it.
- Fix: a receive waiting when the device stopped got `closed` without its lease; the lease now comes back with the error.

- Breaking: the transport concept's `reset()` returns `bool` (false when the device did not finish resetting); `pci_transport::reset()` is bounded instead of waiting forever. New `init_error::reset_timeout`; a reset failure at shutdown panics.
- Fix: a received frame larger than a too-small caller buffer was truncated and reported as received; it now completes with `message_too_long` (stat `rx_too_long`).

## 0.2.0 (2026-12-07, milestone M1b)

- Preview: meets the M1b release criteria ([milestones](../../plan/milestones.md#m1b-definition)): standalone build, tests on GCC, Clang and ASan, example, benchmark, README, footprint gate, fuzz target.
- Event index, checksum offload, link state; MSI-X vector checks, config generation reads.
- VirtIO 1.2 compliance matrix; used-ring fuzz target.

## 0.1.0 (2026-12-06, milestone M1)

- First version, on the M1 path.
