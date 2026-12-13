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
| `net/` | ethernet, ip, udp, tcp, netstack, dhcp, dhcp6, dns, mdns, http, http2, quic, ntp, phy |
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
  tests/           Unit, property and simulation tests for this library only
  fuzz/            vtr_fuzz targets and their seed corpora (a library parsing input)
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

## Libraries to come

A library is planned in [PLAN.md](../PLAN.md) and its phase files, not here; its
directory is created when work on it begins. Each library's README opens with what it
does.
