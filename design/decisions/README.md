# decisions

Architecture decision records. One file per decision, numbered in order: `0001-title.md`.

## Process

1. Copy [template.md](template.md) to the next free number. Status starts as `proposed`.
2. A decision is `accepted` when it is committed with the code or plan change that relies on
   it. The project owner may reopen any record.
3. A record is never deleted. A replaced record gets status `superseded by NNNN` and the new
   record links back.
4. Where a record and [architecture.md](../architecture.md) disagree, the record wins and the
   architecture document gets a pointer to it.
5. Any accepted pay-for-use cost must be stated under Consequences.
6. The header's `Governs:` line names the code and build files the record rules.
   `tools/decisions.py governs --write` adds every component, tool or file that cites
   the record ("decision NNNN"); paths written by hand stay. The sub-decisions of a
   record with more than one are numbered (`tools/decisions.py number NNNN`), so code
   cites "decision 0022 item 14"; a number is never changed or reused. `tools/decisions.py
   check`, in `ci.sh compliance`, fails on a missing line, a dead path, a citing path
   the line does not cover, and a cited item that does not exist.

## Index

| # | Decision | Status |
|---|---|---|
| [0001](0001-license-and-contributions.md) | License and contribution policy | accepted (license pending owner) |
| [0002](0002-naming.md) | Project, namespace, target and package names | accepted |
| [0003](0003-versioning-and-release-topology.md) | Versioning and release topology | accepted (amended 2026-12-07: status levels) |
| [0004](0004-error-handling.md) | Error handling and exception policy | accepted |
| [0005](0005-compilers-and-feature-probes.md) | Supported compilers and freestanding feature probes | accepted |
| [0006](0006-freestanding-standard-headers.md) | Standard headers for native targets | accepted |
| [0007](0007-m1-target.md) | M1 architecture, machine and boot method | accepted |
| [0008](0008-test-and-benchmark-tools.md) | Test, benchmark and fuzzing tools | accepted |
| [0009](0009-feature-composition.md) | Feature composition | accepted |
| [0010](0010-library-layout.md) | Library layout and build helpers | accepted |
| [0011](0011-native-io-api-shape.md) | Native I/O API shape | accepted (first cut) |
| [0012](0012-shared-buffer-model.md) | Shared buffer model | accepted |
| [0013](0013-coroutine-abi-and-frames.md) | Coroutine ABI and frame policy | accepted (first cut) |
| [0014](0014-allocation-api.md) | Allocation API | accepted (first cut) |
| [0015](0015-timer-architecture.md) | Timer architecture | accepted (interface) |
| [0016](0016-single-core-scheduling.md) | Single-core scheduling and freestanding frame policy | accepted (single core) |
| [0017](0017-io-uring-backend.md) | io_uring backend | accepted (first cut) |
| [0018](0018-platform-abstraction.md) | Platform abstraction, x86-64 UEFI | accepted (first cut) |
| [0019](0019-network-stack-scope.md) | Network stack scope and policies for M1 | accepted (first cut) |
| [0020](0020-virtio-net-and-m1-composition.md) | virtio-net driver and M1 composition | accepted (first cut) |
| [0021](0021-entropy-and-secrets.md) | Entropy sources, secrets and keyed hashing | accepted |
| [0022](0022-m1b-scope.md) | M1b scope and network policies | accepted |
| [0023](0023-m1b-performance-targets.md) | M1b performance targets | accepted (first cut) |
| [0024](0024-library-sub-areas.md) | Library sub-areas | accepted |
| [0025](0025-compile-time-hal.md) | Compile-time hardware abstraction layer | accepted |
| [0026](0026-generic-endpoints.md) | Address-family-generic endpoints | accepted |
| [0027](0027-write-options.md) | Write options (flush, shutdown) in the stream contract | accepted |
| [0028](0028-prepared-headers.md) | Prepared header representation | accepted |
| [0029](0029-multicore-execution.md) | Multicore execution, shared state, locality and heap topology | accepted |
| [0030](0030-benchmark-commitments.md) | Benchmark commitments for M2 | accepted |
| [0031](0031-exact-stability-estimators.md) | Exact integer stability estimators, wide integers and the `time` area | accepted |
| [0032](0032-gpsdo-clock-architecture.md) | GPSDO clock architecture: hardware profile, numerics and estimator forms | accepted |
| [0033](0033-color-library.md) | The color library and the `media` area | accepted |
| [0034](0034-reference-tools.md) | Reference generators' third-party tools (pinned mpmath) | accepted |
| [0035](0035-component-names.md) | Component names that differ from their include path and namespace: kept | accepted |
| [0036](0036-platform-abstraction-and-drivers.md) | Platform abstraction (final), driver structure and the AArch64 platform | accepted |
| [0037](0037-multicore-start-and-queue-per-core.md) | Multicore start, per-core state and one VirtIO queue pair per core | accepted |
| [0038](0038-freestanding-standard-library-and-constrained-profile.md) | Standard-library use in freestanding profiles, and the constrained profile | accepted |
| [0039](0039-typed-addresses-and-dma-domains.md) | Typed addresses and per-device DMA domains | accepted |
| [0040](0040-allocator-family-and-frame-allocation.md) | The allocator family and coroutine frame allocation | accepted |
| [0041](0041-riscv32-constrained-profile.md) | The RV32 constrained profile (the RP2350's Hazard3 cores) | proposed |
| [0042](0042-tcp-timestamps-per-build.md) | TCP timestamps and PAWS, SACK, ECN, RACK-TLP and CUBIC, chosen per build | proposed |
| [0043](0043-ipv6-in-the-native-stack.md) | IPv6 in the native stack | proposed |
| [0044](0044-mdns-ipv6-and-dns-sd.md) | mDNS over IPv6, AAAA records and DNS-SD | proposed |
| [0045](0045-crypto-provider-contracts.md) | Crypto provider contracts, algorithm set and the security area | proposed |
| [0046](0046-x509-validation-profile.md) | The X.509 certificate and path-validation profile | proposed |
| [0047](0047-tls-record-layer-and-codec-policy.md) | TLS 1.3 record limits, key schedule shape and codec policy | proposed |
| [0048](0048-http2.md) | HTTP/2: library split, sans-I/O core, fixed limits, abuse budgets and priorities | proposed |
| [0049](0049-board-emulation-environment.md) | QEMU from source, the board test harness and the device-tree compiler | proposed |
| [0050](0050-kernel-image-boot-platform.md) | The AArch64 kernel-image platform | proposed |
| [0051](0051-block-devices-and-storage-model.md) | Block devices, durability and the storage area | proposed |
| [0052](0052-http1-pipelining-and-gather-writes.md) | HTTP/1.1 pipelining, the shared send path and gather writes | proposed |
| [0053](0053-io-buffer-sources.md) | Buffer sources in the I/O contracts | proposed |
| [0054](0054-stream-contract-buffer-exchange.md) | The stream contract: stream-owned operations, buffers given on receive, bytes lent on send | proposed |
| [0055](0055-temperature-and-gain-in-the-gpsdo-loop.md) | Temperature and EFC gain in the running GPSDO loop | proposed |
| [0056](0056-full-ntp-client.md) | The full NTP client: filter, selection, Kalman discipline, convergence bounds | proposed |
| [0057](0057-total-and-theo-edf.md) | EDF of the Total and Theo estimators, MTOT and HTOT bias factors | proposed |
| [0058](0058-oscillator-loop-and-selection.md) | Oscillator support: the PPS loop, the oscillator model and the selection policy | proposed |
| [0059](0059-arm-ip-blocks-smp-and-the-pl011-stream.md) | Shared Arm IP blocks, every core on the kernel-image boards, and the PL011 stream | proposed |
| [0060](0060-first-physical-nics.md) | The first physical NICs: the Intel 82574L and 82576 as one driver with a chip each | proposed |
| [0061](0061-wav-and-file-audio-composition.md) | Reusable WAV and caller-backed file audio processing | proposed |
| [0062](0062-component-names-kept.md) | Directory, include-path and namespace mismatches kept, with a mapping table in `libraries/README.md` | proposed |
| [0063](0063-quic-transport.md) | QUIC: sans-I/O transport, the TLS handshake interface, fixed pools and recovery | proposed |
| [0064](0064-orphans-under-table-pressure.md) | Orphaned TCP connections that stop acknowledging are reset when the table is full | proposed |
| [0065](0065-orphan-drain-limit.md) | The application bounds how long a connection it closed may drain (amends 0064) | proposed |
| [0066](0066-cadence-gem-mdio-phy-and-zcu102-entropy.md) | The Cadence GEM, MDIO and PHY drivers, and entropy on xlnx-zcu102 | proposed |
| [0070](0070-usb-host-stack.md) | The USB host stack: a portable core with a callback transfer, DWC2 in `hal/`, CDC-ECM as a packet device | proposed |
| [0075](0075-tls-quic-mode.md) | The TLS state machines in QUIC mode (`with_quic`), and QUIC's TLS adapter | proposed |
| [0080](0080-sd-cards-and-sdhci.md) | SD cards: a portable card driver over a host-controller concept, the SDHCI first | proposed |
| [0081](0081-lan95xx-usb-ethernet.md) | The LAN95xx USB Ethernet driver: a vendor-protocol packet device in `hal/`, one frame per transfer | proposed |
| [0082](0082-connectable-streaming-filters.md) | Connectable streaming filters with caller-owned storage | proposed |
| [0083](0083-parametric-eq-reference-profile.md) | First parametric EQ reference profile | proposed |
| [0084](0084-section-kernels-and-control-transitions.md) | Section kernels and explicit coefficient transitions | proposed |
| [0085](0085-bass-dynamics-and-wet-frame-stages.md) | Caller-backed bass dynamics and optional wet frame stages | proposed |
| [0086](0086-gpsdo-hat-architecture.md) | The GPSDO HAT: three tiers, the measurement core, the control voltage and the boot clock | proposed |
| [0087](0087-board-tools-kicad-and-freerouting.md) | Board design tools: KiCad 10, boards generated from Python, Freerouting | proposed |
| [0088](0088-peripheral-bus-concepts.md) | Portable peripheral concepts: GPIO, SPI, I²C, I²S and PWM, five libraries over the async-io op slots | proposed |
| [0089](0089-tls-external-test-tools.md) | TLS external test tools: tlsfuzzer, testssl.sh, OpenSSL as a peer | proposed |
| [0090](0090-pcie-enumeration-and-assignment.md) | PCIe enumeration and resource assignment, and what PCI functions attach to | proposed |
| [0091](0091-xhci-host-controller.md) | The xHCI host controller under the USB core: the USB 2 conversation mapped onto slots and contexts | proposed |
| [0092](0092-bcm2837-soc-blocks.md) | The BCM2837's GPIO, clocks, thermal sensor, board detection and framebuffer | proposed |
| [0093](0093-intrusive-timer-heap.md) | An intrusive timer heap; arming a timer cannot fail | proposed |
| [0094](0094-bcm2837-buses-and-dma.md) | The BCM2837's SPI0, AUX SPI and BSC I²C drivers (polled, the BSC's repeated START) and the legacy DMA engine through the DMA domains | proposed |
| [0095](0095-dma-ordering-barriers.md) | DMA ordering barriers: outer-shareable DMB (Linux's dma_wmb/rmb/mb), one header (`hal/barrier`) every ring driver uses | proposed |

Records are added to this index as they land.
