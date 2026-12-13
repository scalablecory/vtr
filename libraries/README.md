# libraries

Portable, independently shippable libraries. Nothing here may depend on `platforms/`, and
portable protocol code may not import hardware or hypervisor APIs.

## Areas

Libraries are grouped by area ([decision 0024](../design/decisions/0024-library-sub-areas.md)).
Only the directories moved: target names (`vtr::<name>`) and include paths
(`<vtr/<name>/...>`) are unchanged.

| Area | Libraries |
|---|---|
| `core/` | core, wide, fmath, linalg, buffer, pools, allocators, core-cache, coro, sync, time, telemetry, random |
| `io/` | async-io, executor, simulation |
| `net/` | ethernet, ip, udp, tcp, netstack, dhcp, mdns, http, http2, quic, ntp, phy |
| `platform/` | acpi, devicetree, pci, topology, machine, regs, usb, serial-bus, gpio, spi, i2c, i2s, pwm (firmware, bus and machine description; HAL concepts; the portable USB host core) |
| `time/` | stability, timebase, robust, estimation, servo, clocksim, gpsdo, oscillator, nmea, hatproto (clock statistics, representation, estimation and control; GNSS receiver protocol; the GPSDO HAT's host protocol; PTP to come). Added by decision 0031, extended by 0032, 0049 and 0086 |
| `media/` | color (typed color spaces, conversion, differences, gamut mapping, pixel formats, Y'CbCr video signals, BT.2100 HDR; images to come); signal-filter (section kernels); audio-sample (PCM/float conversion); wav (RIFF/WAVE); filter-design (coefficient preparation); audio-process (caller-backed cascade); audio-transition (two-bank structural changes); signal-envelope (power/smoothing); gain-curve (bounded compression transfer); audio-dynamics (linked dynamic band); audio-meter (caller-backed sample peak/DC/RMS); contour (enhancement profile preparation; patent-inspired initial default). The area was added by decision 0033 |
| `security/` | crypto (hashes, MACs, KDFs, AEADs, key exchange, signatures, HMAC-DRBG), x509 (certificates, path validation; decision 0046), x509-crypto (x509's signature verifier on crypto), tls (TLS 1.3 client and server, sans-I/O, decision 0047), tls-stream (TLS over any byte stream, as a byte stream; decision 0047 amendment 2). Added by decision 0045 |
| `storage/` | block (memory and fault-injecting devices, slices), partition (MBR, GPT), fat (FAT12/16/32 with long names), exfat, sd (SD memory cards as block devices over a host-controller concept; decision 0080). Added by decision 0051 |

Host-OS, device and machine code is not here but in [`hal/`](../hal/README.md) (decision
0025): `hal/linux/` holds uring, allocators-hosted, random-linux and topology-linux.
`tools/check-deps` refuses a library outside an area, any `hosted`, `driver` or `machine`
component outside `hal/`, and OS or hardware headers or inline assembly in a library.

## Layout of a library

Decision 0010, with the area added by decision 0024:

```text
libraries/<area>/<name>/
  README.md        Purpose, status, supported targets, pay-for-use contract
  CHANGELOG.md     Independent semantic versioning
  CMakeLists.txt   Defines the target vtr::<name>
  include/vtr/<name>/
  src/
  tests/           Unit, property and fuzz tests for this library only
  benchmarks/
  examples/
```

Each library must build, test and benchmark on its own. Tests that span libraries go in the
top-level `tests/`.

## Names that differ

A component's target is `vtr::<name>`, its include path `<vtr/<name>/...>` and its
namespace `vtr::<name>`, with `-` as `_`, except for these (decisions 0035 and 0062: kept,
because renaming would change published targets and every include). For any other
component, `tools/check.py list NAME` prints all three. Add a row when a new mismatch is
unavoidable.

| Directory | Target | Include path | Namespace |
|---|---|---|---|
| `libraries/io/async-io` | `vtr::async-io` | `<vtr/io/...>` | `vtr::io` |
| `libraries/io/executor` | `vtr::executor` | `<vtr/exec/...>` | `vtr::exec` |
| `libraries/io/simulation` | `vtr::simulation` | `<vtr/sim/...>` | `vtr::sim` |
| `libraries/net/netstack` | `vtr::netstack` | `<vtr/net/...>` | `vtr::net` |
| `libraries/core/allocators` | `vtr::allocators` | `<vtr/allocators/...>` | `vtr::alloc` |
| `libraries/core/buffer` | `vtr::buffer` | `<vtr/buffer/...>` | `vtr` |
| `libraries/core/core` | `vtr::core` | `<vtr/core/...>` | `vtr` |
| `libraries/core/coro` | `vtr::coro` | `<vtr/coro/...>` | `vtr` |
| `libraries/core/pools` | `vtr::pools` | `<vtr/pools/...>` | `vtr` |
| `libraries/core/core-cache` | `vtr::core-cache` | `<vtr/core-cache/...>` | `vtr::core_cache` |
| `libraries/core/time` | `vtr::time` | `<vtr/time/...>` | `vtr::time` (clocks and durations; not the `time/` area) |
| `hal/linux/allocators-hosted` | `vtr::allocators-hosted` | `<vtr/allocators_hosted/...>` | `vtr::alloc` |
| `hal/linux/random-linux` | `vtr::random-linux` | `<vtr/random/...>` | `vtr::random` |
| `hal/linux/topology-linux` | `vtr::topology-linux` | `<vtr/topology/...>` | `vtr::topology::linux_sysfs` |
| `hal/cortex_m` | `vtr::cortex_m` | `<vtr/cortex_m/...>` | `vtr::cortex_m` (the project is `vtr-cortex-m`) |
| `hal/x86_64` | `vtr::x86_64` | `<vtr/x86_64/...>` | `vtr::x86_64` (the project is `vtr-x86-64`) |

## Planned libraries

Names describe responsibilities and are not final; some will be merged or split. Directories
exist today only for a few early libraries that have a stub README; the rest are created when
work on them begins. Phase numbers refer to [PLAN.md](../PLAN.md); where two are given, the
first is the subset needed for M1.

| Library | Responsibility | Phase |
|---|---|---|
| `buffer` | Owned and leased buffers, slices, chains, scatter/gather | 1 |
| `allocators` | Memory providers, arenas, independent heaps | 1 |
| `core-cache` | Per-core allocation caches, remote frees batched back to their owner | 7 |
| `pools` | Typed object pools and bounded buffer pools | 1 |
| `async-io` | Completion-oriented I/O contracts, cancellation, capabilities | 1 |
| `time` | Clocks, deadlines, timers | 1 |
| `random`, `random-linux` | Entropy sources, SipHash, protocol randomness (decision 0021) | 6b |
| `simulation` | Deterministic scheduling, virtual devices, fault injection, replay | 1 |
| `executor` | Cooperative execution and structured task lifetime | 2, 7 |
| `sync` | Async locks, semaphores, channels, verified queues | 2, 7 |
| `uring` | Native Linux io_uring backend | 2, 7 |
| `pci`, `acpi` | Hardware discovery | 3 |
| `ethernet`, `ip`, `udp`, `tcp` | Native network stack cores | 4, 9 |
| `netstack` | Integration of the cores into one interface's stack, sockets on the I/O contracts | 4, 9 |
| `dhcp` | DHCPv4 client, later DHCPv6 | 4, 9 |
| `phy` | Ethernet PHYs over MDIO: clause 22 and 45 drivers, auto-negotiation resolution (decision 0066) | 13b |
| `mdns` | mDNS responder, later DNS-SD | 4, 9 |
| `http` | HTTP/1.1 client and server; the field and handler types the other versions share | 5 |
| `http2` | HTTP/2 and HPACK, client and server (decision 0048); HTTP/3 to follow | 11 |
| `quic` | QUIC v1 transport, packet protection, recovery; server endpoint and datagram driver (decision 0063) | 11 |
| `ntp` | SNTP client and server on timebase's TAI time; full NTP later | 7, 13 |
| `platform` | Composition root for bootable applications (today `platforms/x86_64-uefi` and `platforms/aarch64-uefi`) | 3, 6 |
| `telemetry` | Metrics, tracing, diagnostics | 6 |
| `topology`, `topology-linux` | CPU, cache, NUMA and device topology discovery | 7 |
| `machine` | Machine-service concepts a HAL backend implements (DMA, MMIO, interrupts, console) | 7 |
| `regs` | Typed device registers and fields with access policies; native, simulated and traced buses | 8 |
| `serial-bus` | SPI and I2C controller, binding and endpoint concepts, the driver delay concept, simulated controllers (decision 0036's buses) | GPSDO HAT |
| `gpio` | GPIO pins with static or run-time indexes, digital input, output and toggle, edge interrupts as an awaitable, pin mux and pads, claims, the set/clear/level layout, a simulated bank, the contract suite (decision 0088); the BCM2837's bank in `hal/bcm2835` is the no-OS implementation | 13f |
| `spi`, `i2c` | Asynchronous SPI and I²C transactions over one lease: device bindings with explicit mode, bit order, word size, duplex, chip-select timing, addresses and clocks; I²C's NACK, arbitration, clock-stretch and stuck-bus errors; simulated controllers with faults; contract suites (decision 0088) | 13f |
| `i2s`, `pwm` | I²S/TDM streams played and captured back to back with gaps reported; PWM waveforms applied at period boundaries; simulated controllers with faults; contract suites (decision 0088) | 13f |
| `devicetree` | Validating flattened device tree reader (Arm machine description) | 8 |
| `collections` | Specialized queues, maps and rings | As needed |
| `arch-x86`, `arch-arm`, `device-tree` | CPU, MMU and interrupt primitives; discovery | 8 |
| `dns` | Codecs, client, caching resolver | 9 |
| `crypto`, `x509`, `x509-crypto`, `tls`, `tls-stream` | Cryptographic primitives, certificates and their signature verifier on crypto, TLS 1.3, TLS over byte streams | 10 |
| `quic` | QUIC transport | 11 |
| `block`, `partition`, `fat`, `exfat` | Storage and filesystems | 12 |
| `web` | Routing, middleware, service lifecycle | 12 |
| `iocp` | Windows completion-port backend | 13 |
| `usb` | USB host core (chapter 9, transfers, enumeration) and the CDC-ECM class driver (decision 0070); controllers in `hal/` (`hal/dwc2`; `hal/xhci`, decision 0091), the LAN95xx in `hal/lan95xx` (decision 0081) | 13b |
| `sd` | SD memory card protocol as a block device (decision 0080); controllers in `hal/` (`hal/sdhci`) | 13b |
| `flash` | Raw flash | 14 |
