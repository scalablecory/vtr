# 0023: M1b performance targets

- Status: accepted (first cut of the benchmark commitments of phase 7)
- Date: 2026-12-07
- Phase: 6b
- Governs: `examples/web-app/`

## Context
M1b item 8 asks for performance targets set from measured baselines, met by
profile-guided fixes, with numbers. Until now `design/performance-targets.md` listed
candidate targets copied from the architecture draft, none measured.

The measurements come from two tools:
- `examples/web-app/tests/perf_test.py`: the three compositions end to end, with the Linux
  kernel stack on the same machine as the reference.
- `tools/bench/collect.py`: the per-library microbenchmarks, whose baselines are in each
  library's README.

The only machine is a shared developer laptop (Intel Core i7-4810MQ, 4 cores and 8
threads, 2.8 GHz). Other workloads move its load average between 5 and 12. Under load,
every figure falls, the kernel reference included: at 8 connections, 135k req/s at load
5.6 against 32k at load 11.4.

## Alternatives
1. **Absolute numbers only.** Easy to state, but on this machine they test the load
   average as much as the code.
2. **Ratios to the kernel stack measured in the same run.** These hold up better under
   load, but the image suffers more than the processes do, because its vCPU competes for
   a core.
3. **Ratios, plus absolute floors that apply on a quiet machine** (load average below 6,
   best of 3 runs). This is the choice.

## Decision
The targets apply to the development machine above, at load average below 6, best of 3
runs of `perf_test.py`. "Kernel" means the Linux-sockets composition in the same run.

| Measure | Native stack on TAP | Bootable image (QEMU/KVM, virtio, no vhost) |
|---|---|---|
| wrk req/s, 1 connection | at least 75% of kernel | at least 45% of kernel |
| wrk req/s, 8 and 24 connections | at least 75% of kernel | at least 65% of kernel |
| wrk p99, 8 connections | at most 1 ms | at most 2 ms |
| chargen download (64 MiB) | at least 150 MB/s | at least 100 MB/s |
| discard upload (64 MiB) | at least 180 MB/s | at least 150 MB/s |
| start to first HTTP 200 | at most 12 s | at most 15 s (firmware excluded) |
| entry to driver up | | at most 50 ms |

Microbenchmarks: the numbers recorded in each library's README are budgets. Each is the
minimum ns/op over 5 runs of `tools/bench/collect.py`, measured at load below 6. A change
that makes one more than 25% slower says why in its commit, or is fixed.

These stand from the architecture draft and are tracked in
`design/performance-targets.md`:
- no heap allocation in the hot paths;
- no global locks on core-local paths;
- idle CPU near zero.

Throughput limits that belong to the platform, not to the code, are not targets:
- per-frame TAP syscalls;
- QEMU's userspace virtio backend without vhost;
- the kernel's own loopback, which the discard reference uses: its 2.7 GB/s is a memory
  copy, not a network path.

Time to ready is dominated by protocol waits the standards require:
- DHCP's exchange;
- RFC 5227 probing: a random wait of up to 1 s, three probes 1-2 s apart, then 2 s, so
  4-7 s;
- mDNS probing and announcing.

Making the waits shorter would break those rules. The runtime's own share is the
platform stage (UEFI entry to `app_main`) plus driver bring-up. On QEMU/KVM it is about
11 ms plus 32 ms; it was 42 ms plus 32 ms before the TSC frequency came from kvmclock.
Target: under 50 ms from entry to driver up, printed by the image on every boot. The
architecture draft's 10 ms candidate held for the platform stage alone.

## Consequences
- A failing target is investigated against the kernel ratio first. If the ratio holds
  and only the absolute number falls, the cause is the machine, not the code.
- Phase 7's benchmark commitments replace this first cut with dedicated, pinned hardware
  and narrower bands.
- The image's per-request latency is bounded by QEMU's exits per notification. vhost-net,
  or a polling virtio mode, would move it, and both are outside M1b.

## Evidence
- Quiet baseline, 2026-12-07 (load 5.6), before the fixes below:
  - TAP: 30.7k, 125k and 122k req/s at 1, 8 and 24 connections; 95%, 93% and 77% of
    kernel. p99 at 8 connections 347 us. Chargen 181 MB/s, discard 208 MB/s. Ready
    6.05 s.
  - Image: 16.5k, 102k and 132k req/s; 51%, 76% and 84% of kernel. p99 at 8 connections
    1.01 ms. Chargen 131 MB/s, discard 213 MB/s. Ready 8.48 s after the firmware's
    2.31 s.
  - Ready times later rose by the RFC 5227 probing that the compliance work added: TAP
    9.7-11 s, image 13-17 s under load.
- Profile-guided fixes, each with before and after numbers in its commit:
  - The platform stage: TSC calibration timed three 10 ms firmware stalls. It now reads
    the frequency from KVM's pvclock parameters, which takes microseconds. The platform
    stage went from 42.3 ms to 11.1 ms; calibration was 37.9 ms of the 42.3. The stall
    method had also been 0.19% fast (2,798,869 against 2,793,530 kHz), which made uptime
    drift by about 2.7 minutes a day.
  - `16b689d`: received TCP data skips the receive ring when a reader waits. Bulk receive
    on TAP: best 220 → 251 MB/s; median app user CPU per 256 MiB 0.62 → 0.50 s.
  - `abaa945`: four TAP reads in flight. App user CPU on discard 0.55-0.58 → 0.37-0.38 s;
    on chargen 1.40 → 1.19-1.27 s.
- `perf` sampling is not available here (`perf_event_paranoid` is 4 and there is no
  root), so "profile" means the CPU split (`/proc/<pid>/stat` user and kernel time during
  a transfer), A/B runs of two binaries, and the microbenchmarks.
- The measurement under load (2026-12-07, load 11.4) is kept in
  `examples/web-app/README.md` to show the spread. TAP kept 102%, 105% and 94% of kernel;
  the image fell to 34%, 40% and 55%.
