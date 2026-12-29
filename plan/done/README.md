# Finished phases, and where things went

The files here are records: their words stay as they were, and only their links are
mended. What landed when is in [the history](../history.md). [dropped.md](dropped.md)
lists items that left the plan without being done, each with its reason.

## Finished phases

| Phase | What it built |
|---|---|
| [0](phase-00-foundations.md) | Decisions, process, build and the QEMU test scaffolding |
| [1](phase-01-core-primitives.md) | Buffers, allocation interfaces, I/O contracts, time, simulation |
| [2](phase-02-executor-io-uring.md) | The executor, async synchronization and `uring`, single core |
| [3](phase-03-native-boot.md) | Native boot on QEMU |
| [4](phase-04-ipv4.md) | Ethernet, ARP, IPv4, UDP, TCP, DHCPv4, mDNS |
| [5](phase-05-http1.md) | HTTP/1.1 |
| [6](phase-06-virtio-web-app-m1.md) | VirtIO-net and the web application on QEMU and Linux (M1) |
| [6b](phase-06b-m1-completion-m1b.md) | M1 completed (M1b); the 24-hour soak is deferred indefinitely |
| [6c](phase-06c-m1-hardening-m1c.md) | M1 hardened (M1c) |
| [7](phase-07-multicore-m2.md) | Multicore executor, HTTP client, SNTP, standalone releases (M2) |
| [8](phase-08-second-arch-m3.md) | AArch64 and a constrained profile, on QEMU (M3) |
| [9](phase-09-protocol-completeness.md) | IPv6, the full TCP, DNS |
| [10](phase-10-tls-m4.md) | Crypto, X.509, TLS (M4) |
| [11](phase-11-http2-http3.md) | HTTP/2's remainder, QUIC and HTTP/3 (M5) |
| [11b](phase-11b-io-model.md) | One I/O model, IPv6 on hosted sockets (M5) |
| [12](phase-12-storage.md) | Block devices, NVMe, partitions, FAT, exFAT |
| [12g](phase-12g-showcase.md) | The hello-web showcase (M5) |
| [13b](phase-13b-emulated-devices.md) | The M1 application on QEMU's `raspi3b`, `xlnx-zcu102` and `q35` |

A file here of a phase that is still open holds its finished items in full.

**Two counts of open items.** `tools/plan.py left` counts the unticked boxes of the phase
files: 1,727 on 2026-12-28. `tools/plan.py census` counts those of `plan/tools.md` and
`plan/upkeep.md` too: 2,328 that day. The other 601 were there before; none was added.

## Closed on 2026-12-28, when the plan was arranged around M6

An old number is never used again. Text and code comments that name one of these phases
mean the file here; its open items are in the phases on the right.

| Closed | Its open items went to |
|---|---|
| [12h](phase-12h-showcase-performance.md) hello-web performance | [16](../phase-16-performance-loop.md): tables that grow, the showcase's numbers, TechEmpower; [17](../phase-17-memory-and-size.md): memory, code size; [18](../phase-18-hello-web-edges.md): security diagnostics, console, repeat runs, small edges; [12k](../phase-12k-review-speed-findings.md): the I/O path, HTTP and routing, benchmarks; [12c](../phase-12c-local-network.md): RFC 8305 and 6724; [15d](../phase-15d-rpi-3b.md): one check of the console on a board |
| [12n](phase-12n-board-support.md) board support pages | [21](../phase-21-bus-and-chip-apis.md) |
| [13k](phase-13k-hardware-ready.md) hardware-ready | [25](../phase-25-pi-3b-emulated.md): items 1 to 4, 8, 9, 19, 20, 23; [26](../phase-26-boards-emulated.md): items 10 to 18, 21, 22; [15d](../phase-15d-rpi-3b.md): the Pi 3B's check sheet; [13g](../phase-13g-virtual-machines.md): text on a slow framebuffer |

Parts of phases that stay open:

| From | Went to |
|---|---|
| 12m, batches 1, 2; 3; 4, 5; 7, 8; 11, 12; 9, 10, 14, 15; 13a to 13c | [30](../phase-30-core-io-apis.md); [19](../phase-19-web-apis.md); [23](../phase-23-network-apis.md); [20](../phase-20-storage-time-media-apis.md); [31](../phase-31-media-apis.md); [21](../phase-21-bus-and-chip-apis.md); [24](../phase-24-operating-system-apis.md) |
| 12m, the Pi 3B's components; `hyperv`, `virtio`; handlers as types, TSM-1 | [25](../phase-25-pi-3b-emulated.md); [13g](../phase-13g-virtual-machines.md); [16](../phase-16-performance-loop.md) |
| 13f, BCM2837; RP1, RP2350, the Zero 2 W's gadget mode | [25](../phase-25-pi-3b-emulated.md); [26](../phase-26-boards-emulated.md) |
| 13g, the Windows backends; hello-web's large answers | [22](../phase-22-windows.md); [16](../phase-16-performance-loop.md) |
| 13e, the bench; 14, the part on QEMU; 15, NUMA | [27](../phase-27-gpsdo-hat-bench.md); [28](../phase-28-clouds-emulated.md); [26](../phase-26-boards-emulated.md) |

## The milestones' old numbers

Text written before 2026-12-28 uses these:

| Then | Now | Then | Now |
|---|---|---|---|
| M5b framework | M9 | M9 Hyper-V and Windows | M8; Windows in M9 |
| M5c usage and APIs | M11 | M10 to M16, a board each | M14 |
| M6 hello-web's performance | M6; the rest in M9, M10 | M17 GPSDO HAT | M13; its bench in M14 |
| M7 encrypted DNS | M12 | M18 the rest | M13; 12e in M10 |
| M8 Raspberry Pi drivers | M7, M10, M13 | M19 clouds | M13 on QEMU; M15 |
