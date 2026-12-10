# Changelog: virtio

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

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
