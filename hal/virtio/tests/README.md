# virtio tests

The evidence behind the Verification summary in `../README.md`. The mutations are
in `mutations.json` (`tools/mutate.py --spec hal/virtio/tests/mutations.json`).

## virtio_test (virtio-net)

`tests/virtio_test.cpp` against a simulated device model (`tests/sim_device.hpp`):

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
misplaced structures of types the driver does not use (ignored).

## virtio_blk_test (virtio-blk)

`tests/blk_test.cpp` against a simulated device (`tests/sim_blk_device.hpp`):
negotiation and geometry, the shared block contract (`io/testing/block_contract.hpp`)
with a write-back cache and again with 4 KiB blocks, write-through and a small queue,
LBA-to-sector translation, FUA as a write then a flush, the device's error statuses, a
short used length, used entries naming no request, completions in reverse order, an
abandoned request keeping its buffer until the device answers, a full queue and a refused
DMA mapping, shutdown with requests in flight, DEVICE_NEEDS_RESET, a read-only device,
initialization failures, a `size_max` below the block size and a `seg_max` of 0 refused
at init (the model reports any segment over `size_max` or past `seg_max`), and 32-bit
PCI configuration reads.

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
