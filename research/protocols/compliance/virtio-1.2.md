# VIRTIO 1.2: driver requirements (PCI transport, split virtqueues, network device)

Scope: the driver in `hal/virtio`: `pci_transport` (section 4.1, modern interface),
`split_queue` (2.7) and `net_device` (5.1) with the features it negotiates (VERSION_1,
MAC, STATUS, RING_EVENT_IDX, CSUM, GUEST_CSUM). The rows are the "Driver Requirements"
sections for those parts; legacy and transitional interfaces, packed virtqueues (2.8),
virtqueue reset, indirect descriptors, notification data, shared memory, control
commands other than VQ_PAIRS_SET (rows 37 to 41 cover MQ, negotiated with several pairs
since 2026-12-09) and every network feature not negotiated (MRG_RXBUF, RSS, TSO, MTU,
...) are n/a.
Tests are `virtio_test` cases unless named otherwise; `virtio_used_ring_fuzz` drives the
used ring with hostile input, and `m1_uefi` (`m1_test.py`) runs the driver on QEMU's
device. The simulated device checks the driver-side rules of rows 1, 2, 4, 9-13, 18 and
27 on every access, and every test's fixture fails if one was broken; "the simulated
device catches a driver that breaks the device rules" shows that each check fires.
2026-12-08.

| # | Section | Level | Requirement | Status | Code | Test |
|---|---|---|---|---|---|---|
| 1 | 2.1.1 | MUST, MUST NOT | status bits set step by step, never cleared | met | `net_device::init` | "initializes, negotiates VERSION_1 and MAC, and fills the receive ring" (checked by the device); "the simulated device catches a driver that breaks the device rules" |
| 2 | 2.1.1 | MUST | after FAILED, reset before initializing again | met: `fail` resets, and `init` always starts with a reset | `fail`, `init` | "initializes, negotiates VERSION_1 and MAC, and fills the receive ring" (failed initializations; checked by the device) |
| 3 | 2.1.1 | SHOULD NOT | rely on completions while DEVICE_NEEDS_RESET is set | met: `link_changed()` (called on the config-change interrupt) reads the bit; the device is reset and stopped, its buffers released after the reset, the link reported down and `needs_reset` counted. Re-initialization is left to the composition (decision 0022) | `net_device::link_changed` | "a device that needs a reset is stopped and its buffers released" |
| 4 | 2.2.1, 3.1.1 | MUST NOT, MUST | accept only offered features, none depending on one not accepted; none after FEATURES_OK; FAILED if FEATURES_OK does not stick | met: the accepted set is offered and wanted | `init` | "initializes, negotiates VERSION_1 and MAC, and fills the receive ring" (rejected features; checked by the device) |
| 5 | 2.2.1 | SHOULD, MUST | without VERSION_1: legacy mode, or FAILED and stop | met: FAILED (no legacy interface) | `init` | "initializes, negotiates VERSION_1 and MAC, and fills the receive ring" |
| 6 | 2.4.2, 4.1.4.3.2 | SHOULD, MUST | reset complete when device_status reads 0; wait for that before reinitializing | met | `pci_transport::reset` | "a device that does not reset fails initialization and takes nothing"; "the PCI transport takes the first usable structures and maps what it uses (VIRTIO 1.2 4.1.4)" |
| 7 | 2.5.1 | SHOULD | read multi-field configuration under an unchanged config_generation | met since 2026-12-07 (the MAC was read once) | `init` | "initializes, negotiates VERSION_1 and MAC, and fills the receive ring" |
| 8 | 2.5.1 | MUST | optional configuration fields only when their feature is offered | met: MAC and status only when negotiated | `init`, `read_link` | "link state comes from the status field when negotiated" |
| 9 | 2.7.1 | MUST | ring parts aligned (descriptors 16, avail 2, used 4) | met: 64-byte aligned parts | `split_queue` | "the simulated device catches a driver that breaks the device rules" (checked in every test) |
| 10 | 2.7.4.2 | MUST | device-writable descriptors after device-readable ones | met: receive chains are all writable, transmit chains all readable | `post_rx`, `try_transmit` | "rings wrap many times, with out-of-order transmit completion" (checked by the device) |
| 11 | 2.7.5.2 | MUST NOT | no chain longer than 2^32 bytes or looping | met: two descriptors per chain | `post_rx`, `try_transmit` | "rings wrap many times, with out-of-order transmit completion" (checked by the device) |
| 12 | 2.7.5.3.1 | MUST NOT | no INDIRECT unless negotiated; no chain longer than the queue | met: never indirect; chains of two | `post_rx`, `try_transmit` | "rings wrap many times, with out-of-order transmit completion" (checked by the device) |
| 13 | 2.7.6.1 | MUST NOT | never decrement the available idx | met | `split_queue::publish` | "rings wrap many times, with out-of-order transmit completion" (checked by the device) |
| 14 | 2.7.7.1 | MUST | used-buffer suppression: flags 0 or 1 without EVENT_IDX, 0 with it; spurious notifications handled | met | `set_interrupts` | "event indexes suppress notifications and interrupts" |
| 15 | 2.7.8.3 | MUST NOT, SHOULD | nothing assumed past `len` of a used buffer | met: a length beyond the buffer is counted and the buffer reposted | `take_rx` | "transmit backpressure, hostile used ids, small receive buffers"; `virtio_used_ring_fuzz` |
| 16 | 2.7.10.1 | MUST, SHOULD NOT | used ring flags initialized to 0; without EVENT_IDX notify unless NO_NOTIFY; with it notify exactly when idx crossed avail_event, ignoring the flag | met | `split_queue::needs_notify`, `init` | "event indexes suppress notifications and interrupts" |
| 17 | 2.7.13.3.1, 2.7.13.4.1 | MUST | a barrier before the idx update and before reading flags or avail_event | untested: release and full fences are in place (by inspection); the single-threaded simulator cannot observe ordering, and `m1_uefi` runs on one vCPU | `publish`, `needs_notify` | |
| 18 | 3.1.1 | MUST | the initialization sequence; no notifications before DRIVER_OK | met: buffers are posted before DRIVER_OK, the first notification after it | `init` | "initializes, negotiates VERSION_1 and MAC, and fills the receive ring" (checked by the device) |
| 19 | 3.1.1 | SHOULD, MUST NOT | FAILED on an irrecoverable error, and stop | met | `fail` | "initializes, negotiates VERSION_1 and MAC, and fills the receive ring" |
| 20 | 3.3.1 | MUST NOT, MUST | exposed buffers not altered or freed while the queue is live: reset first | met | `shutdown`, `fail` | "shutdown resets the device before releasing in-flight buffers" |
| 21 | 4.1.2.2 | MUST | match vendor 0x1AF4 with device 0x1040 + type, any revision | met (also the transitional ID, whose modern interface is used) | `pci_device_net_modern`, platform probe | `m1_test.py` (`m1_uefi`, on QEMU's device) |
| 22 | 4.1.3.1 | MUST | configuration accessed at each field's width, aligned | met since 2026-12-07 (the 16-bit status was read as two bytes) | `pci_transport::config16` | "link state comes from the status field when negotiated" (read through `config16`) |
| 23 | 4.1.4.1 | MUST | ignore capabilities with a reserved cfg_type or BAR; accept a longer cap_len and length | met | `pci_transport::probe` | "the PCI transport takes the first usable structures and maps what it uses (VIRTIO 1.2 4.1.4)" |
| 24 | 4.1.4.1 | SHOULD | the first instance of each structure type | met | `probe` | "the PCI transport takes the first usable structures and maps what it uses (VIRTIO 1.2 4.1.4)" |
| 25 | 4.1.4.1 | SHOULD | map only as much as needed | met since 2026-12-07 (whole structures were mapped), except the notification structure, whose extent depends on the queues | `probe` | "the PCI transport takes the first usable structures and maps what it uses (VIRTIO 1.2 4.1.4)" |
| 26 | 4.1.4.1, 4.1.4.3.2 | MUST NOT | no writes to capability structures or to device_feature, num_queues, config_generation, queue_notify_off | met | `pci_transport` | "the PCI transport takes the first usable structures and maps what it uses (VIRTIO 1.2 4.1.4)" (a whole initialization and shutdown) |
| 27 | 4.1.4.3.2 | MUST, MUST NOT | queue_size a power of two; queue fields set before queue_enable; never write 0 to queue_enable | met since 2026-12-07 for the size (a configured size that was not a power of two was used as is) | `init`, `setup` | "initializes, negotiates VERSION_1 and MAC, and fills the receive ring" (size 200; checked by the device) |
| 28 | 4.1.4.5.2 | SHOULD NOT | with MSI-X, no ISR read for queue interrupts | met: the ISR is never read with MSI-X | `net_device` | "rings wrap many times, with out-of-order transmit completion" (the device counts ISR reads) |
| 29 | 4.1.5.1.2.2 | MUST, MUST NOT | a vector inside the MSI-X table; verify the mapping by reading it back | met since 2026-12-07 (vectors were written unchecked): a refused vector fails initialization | `setup_queue`, `set_config_vector` | "initializes, negotiates VERSION_1 and MAC, and fills the receive ring" |
| 30 | 4.1.5.4.2 | MUST | one interrupt for configuration and queues handled | met: configuration changes are re-read on their own vector, and the link state also on poll | `link_changed` | "link state comes from the status field when negotiated" |
| 31 | 5.1.4.2 | SHOULD, MUST | negotiate MAC and use it; otherwise a locally administered address | met (02:76:74:72:00:00) | `init` | "initializes, negotiates VERSION_1 and MAC, and fills the receive ring"; "without the MAC feature the driver uses a local address (VIRTIO 1.2 5.1.4.2)" |
| 32 | 5.1.4.2 | SHOULD | without STATUS assume the link up; with it read the status bit | met | `read_link` | "link state comes from the status field when negotiated" |
| 33 | 5.1.6.2.1 | MUST | transmit header: num_buffers 0; flags 0 without CSUM; no gso_type without TSO/UFO; never DATA_VALID or RSC_INFO | met: the header is zeroed per frame | `try_transmit` | "checksum offload marks TCP and UDP frames; the device completes them" |
| 34 | 5.1.6.2.1 | MUST | NEEDS_CSUM: csum_start and csum_offset set, the pseudo-header sum in place | met for unfragmented IPv4 TCP and UDP | `mark_checksum` | "checksum offload marks TCP and UDP frames; the device completes them" |
| 35 | 5.1.6.3.1 | SHOULD | receive buffers of at least 1526 bytes without MRG_RXBUF | met: the 12-byte header plus 1514 or more | `post_rx` | "initializes, negotiates VERSION_1 and MAC, and fills the receive ring" |
| 36 | 5.1.6.4.2 | MUST, MUST NOT | ignore unknown receive flags; csum fields only with NEEDS_CSUM; the checksum trusted only with NEEDS_CSUM or DATA_VALID | met | `take_rx` | "the device's checksum verdict on received frames is reported per frame" |
| 37 | 5.1.3.1 | MUST | MQ only with CTRL_VQ | met: both or neither, with several pairs only (2026-12-09) | `init` | "several pairs are negotiated and set through the control queue"; "a device with fewer pairs, or without MQ, gets what it has" |
| 38 | 5.1.6.5.5 | MUST | the virtqueues configured before VQ_PAIRS_SET enables them | met: every pair's queues are set up before DRIVER_OK, the command after | `init`, `set_pairs` | "several pairs are negotiated and set through the control queue" |
| 39 | 5.1.6.5.5 | MUST NOT | virtqueue_pairs of 0 or above max_virtqueue_pairs | met: the smaller of MaxPairs and the device's (at least 1) | `init` | "a device with fewer pairs, or without MQ, gets what it has" |
| 40 | 5.1.6.5.5 | MUST | only transmitq1 used before VQ_PAIRS_SET | met: the command is sent inside `init`, before anything can transmit | `init` | "several pairs are negotiated and set through the control queue" |
| 41 | 5.1.6.5.5 | MUST NOT | no packets on transmit queues past virtqueue_pairs once the command is placed | met: a pair that was not started (past the count, or after a refusal) is closed | `net_queue::live`, `try_transmit` | "a refused pair count leaves one pair; an unanswered one fails init" |
