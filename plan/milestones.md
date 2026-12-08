# Milestone definitions

## M1 definition

One application source that:

1. Obtains its IPv4 address, netmask and gateway with DHCPv4, and renews the lease.
2. Answers mDNS queries for its `<hostname>.local` name with its address.
3. Runs an HTTP/1.1 server whose response contains a fixed greeting and a timer value read
   at request time (uptime from the monotonic clock), so successive responses differ.

built, without changes to the application logic, as three compositions:

| Composition | I/O underneath | DHCPv4 | mDNS | HTTP |
|---|---|---|---|---|
| **No OS**: bootable image on QEMU | VirtIO-net, native TCP/IP stack | Native client | Native UDP | Native TCP |
| **Linux**: ordinary process | io_uring on kernel sockets | Not applicable; the OS owns the address | io_uring UDP socket | io_uring TCP socket |
| **Linux, native stack**: ordinary process | io_uring on a TAP device, native TCP/IP stack | Native client | Native UDP | Native TCP |

The first two are the product: the same libraries with and without an operating system. The
third is the development vehicle: it runs the entire no-OS network path, DHCP included, as a
Linux process under sanitizers and a debugger, and differs from the bootable image only in
the packet device and the platform beneath it.

M1 is reached when an automated test, run in CI with no hardware, starts each composition,
resolves the name over mDNS from outside it, issues two HTTP requests, and checks the
greeting and that the timer value advanced; and when the footprint tooling confirms that the
Linux sockets build links no native TCP/IP, driver or platform code and the bootable image
links no io_uring code. The application is written as ordinary coroutine code against the
libraries; DHCP, mDNS and HTTP run as concurrent tasks on the executor.

Out of scope for M1: IPv6, TLS, DNS-SD service advertisement, multicore, a second
architecture, HTTP client, storage, advanced io_uring features beyond what the three
compositions need.

## M1b definition

M1 proved the slice works. M1b makes it complete: the same application and scope (IPv4,
DHCPv4, mDNS host name, HTTP/1.1 server, three compositions, single core), with every
library on its path finished to the release criteria for that scope instead of a tested
subset. It comes from the post-M1 review (2026-12-07), which found that phases 4 to 6 were
marked done while missing parts of the every-phase rules (fuzzing, benchmarks), with a
predictable TCP ISN secret, without a simulated composition, and with performance
claimed but never measured.

M1b is reached when all of these hold, each checked by a test or a recorded measurement:

1. **Release criteria.** Every M1-path library (`core` through `telemetry`, `virtio`,
   `uring`, the platform) meets the every-phase rules ([rules.md](rules.md)), and `tools/check-release`
   verifies the mechanical parts in CI (standalone build, test and benchmark targets, fuzz
   target for each untrusted-input parser, standalone example, README sections,
   footprint gates, freestanding link).
2. **Standards compliance at requirement level.** For each specification in the standards
   register that M1 implements, a compliance matrix lists every MUST and SHOULD of the
   implemented subset with its status and the test that covers it. No MUST is unmet; every
   unmet SHOULD has a recorded reason. Deviations that remain are listed in the M1b
   decision record.
3. **No predictable secrets.** An entropy source exists in all three implementations
   (bare metal, Linux, simulator) and passes one contract suite; TCP ISNs use a keyed PRF
   (RFC 6528), and every secret or seed in the M1 libraries comes from it, with no config
   default.
4. **Deterministic whole-application testing.** The M1 application also runs as a
   simulated composition in ctest: fixed seeds, the link fault matrix, at least 1,000
   clients, and at least 7 days of virtual uptime with DHCP renewals, without growth in pool
   usage, slot usage or timers.
5. **Fuzzing.** Every untrusted-input parser and the stateful TCP input path has a fuzz
   target; a recorded campaign of at least one CPU-hour per target finds nothing open, and
   the corpora replay in every CI run.
6. **Interoperability and impairment.** The M1 test passes against a second DHCP server
   and a second mDNS resolver implementation, HTTP load generators drive all three
   compositions, and the TAP and QEMU compositions pass the M1 test through `tc netem`
   loss, delay, reordering and duplication.
7. **Soak.** *Deferred indefinitely by the owner (2026-12-07); not required for M1b.*
   The bootable composition runs 24 hours under continuous mixed load with lease
   renewals, with constant memory and no errors (run on demand and before M1b is declared,
   not in every CI run).
8. **Performance measured and acted on.** Benchmarks exist for every hot path, end-to-end
   throughput and latency of all three compositions are measured against the Linux kernel
   stack on the same machine, the targets set from those baselines in a decision record are
   met, and each performance change landed with before and after numbers.
9. **Pay-for-use held.** The M1 footprint gates still pass, and each new feature in this
   phase (Nagle, delayed ACK, offloads, reassembly, streaming bodies) is either free when
   unselected or its cost is stated in a decision record.
