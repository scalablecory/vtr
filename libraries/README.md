# libraries

Portable, independently shippable libraries. Nothing here may depend on `platforms/`, and
portable protocol code may not import hardware or hypervisor APIs.

## Areas

Libraries are grouped by area ([decision 0024](../design/decisions/0024-library-sub-areas.md)).
Only the directories moved: target names (`vtr::<name>`) and include paths
(`<vtr/<name>/...>`) are unchanged. An area is a topic, not a layer: a library may
depend on one in another area (`core/sync` on `io/executor`), and the dependency rules
are in `tools/check-deps/rules.json`, not in the directory names. Each area's README says
what each library is for, how they depend on each other and what conventions they share.

| Area | Libraries |
|---|---|
| [`core/`](core/README.md) | core, wide, wide-text, fmath, linalg, charconv, parse, members, buffer, pools, allocators, arena, gheap, coro, sync, time, telemetry, log, random, unwind, throw-trace, cxxabi, c-functions |
| [`io/`](io/README.md) | async-io, executor, simulation |
| [`net/`](net/README.md) | ethernet, ip, udp, tcp, netstack, dhcp, dhcp6, linklocal, dns, dns-over-tls, mdns, network, network-testing, neighbors, net-config, net-config-testing, uri, field-coding, qpack, http, http2, web, web-client, web-json, web-server, quic, http3, ntp, ntp-keeper, memcached, postgres, phy |
| [`platform/`](platform/README.md) | acpi, devicetree, pci, topology, machine, regs, usb, usb-device, serial-port, serial-bus, gpio, spi, i2c, i2s, pwm, adc |
| [`time/`](time/README.md) | stability, timebase, robust, estimation, servo, clocksim, gpsdo, oscillator, nmea, hatproto |
| [`media/`](media/README.md) | audio, audio-effect, audio-output, color, theme, signal-filter, audio-sample, wav, filter-design, audio-process, audio-transition, signal-envelope, signal-resample, gain-curve, audio-dynamics, audio-meter, contour, text-grid, canvas, raster |
| [`security/`](security/README.md) | crypto, passwords, secrets, x509, x509-crypto, tls, tls-stream, tls-connect |
| [`storage/`](storage/README.md) | block, partition, fat, exfat, sd, sdio, flash, spi-nor, kept, drive, any-drive |
| [`formats/`](formats/README.md) | json, qr |

Host-OS, device and machine code is not here but in [`hal/`](../hal/README.md) (decision
0025); its README lists what is there.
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
| `libraries/net/network` | `vtr::network` | `<vtr/net/...>` | `vtr::net` |
| `libraries/net/dns-over-tls` | `vtr::dns-over-tls` | `<vtr/dns/...>` | `vtr::dns` |
| `libraries/net/web-client` | `vtr::web-client` | `<vtr/web/...>` | `vtr::web` |
| `libraries/net/web-server` | `vtr::web-server` | `<vtr/web/...>` | `vtr::web` |
| `libraries/security/tls-connect` | `vtr::tls-connect` | `<vtr/tls/...>` | `vtr::tls` |
| `libraries/core/allocators` | `vtr::allocators` | `<vtr/allocators/...>` | `vtr::alloc` |
| `libraries/core/arena` | `vtr::arena` | `<vtr/arena/...>` | `vtr::alloc` (decision 0114: `alloc::arena`) |
| `libraries/core/buffer` | `vtr::buffer` | `<vtr/buffer/...>` | `vtr` |
| `libraries/core/core` | `vtr::core` | `<vtr/core/...>` | `vtr` |
| `libraries/core/coro` | `vtr::coro` | `<vtr/coro/...>` | `vtr` |
| `libraries/core/pools` | `vtr::pools` | `<vtr/pools/...>` | `vtr` |
| `libraries/core/time` | `vtr::time` | `<vtr/time/...>` | `vtr::time` (clocks and durations; not the `time/` area) |
| `libraries/core/wide-text` | `vtr::wide-text` | `<vtr/wide/text.hpp>` | `vtr::wide` |
| `hal/linux/allocators-hosted` | `vtr::allocators-hosted` | `<vtr/allocators_hosted/...>` | `vtr::alloc` |
| `hal/linux/desk-board` | `vtr::desk-board` | `<vtr/desk/...>` | `vtr::desk` |
| `hal/linux/dns-linux` | `vtr::dns-linux` | `<vtr/dns/...>` | `vtr::dns` |
| `hal/linux/gheap-linux` | `vtr::gheap-linux` | `<vtr/gheap/linux.hpp>` | `vtr::gheap` |
| `hal/linux/log-linux` | `vtr::log-linux` | `<vtr/log/...>` | `vtr::log::linux_stderr` |
| `hal/linux/malloc-shim` | `vtr::malloc-shim` | `<vtr/malloc_shim/...>` | `vtr::malloc_shim` |
| `hal/linux/net-linux` | `vtr::net-linux` | `<vtr/net/...>` | `vtr::net` |
| `hal/linux/random-linux` | `vtr::random-linux` | `<vtr/random/...>` | `vtr::random` |
| `hal/linux/secrets-linux` | `vtr::secrets-linux` | `<vtr/secrets/...>` | `vtr::secrets` |
| `hal/linux/topology-linux` | `vtr::topology-linux` | `<vtr/topology/...>` | `vtr::topology::linux_sysfs` |
| `hal/linux/x509-linux` | `vtr::x509-linux` | `<vtr/x509/...>` | `vtr::x509` |
| `hal/windows/allocators-windows` | `vtr::allocators-windows` | `<vtr/allocators_windows/...>` | `vtr::alloc` |
| `hal/windows/audio-effect-windows` | `vtr::audio-effect-windows` | `<vtr/audio_effect/...>` | `vtr::audio_effect` |
| `hal/windows/dns-windows` | `vtr::dns-windows` | `<vtr/dns/...>` | `vtr::dns` |
| `hal/windows/gheap-windows` | `vtr::gheap-windows` | `<vtr/gheap/windows.hpp>` | `vtr::gheap` |
| `hal/windows/log-windows` | `vtr::log-windows` | `<vtr/log/...>` | `vtr::log::windows_console` |
| `hal/windows/net-windows` | `vtr::net-windows` | `<vtr/net/...>` | `vtr::net` |
| `hal/windows/random-windows` | `vtr::random-windows` | `<vtr/random/...>` | `vtr::random` |
| `hal/windows/secrets-windows` | `vtr::secrets-windows` | `<vtr/secrets/...>` | `vtr::secrets` |
| `hal/windows/x509-windows` | `vtr::x509-windows` | `<vtr/x509/...>` | `vtr::x509` |
| `hal/cortex_m` | `vtr::cortex_m` | `<vtr/cortex_m/...>` | `vtr::cortex_m` (the project is `vtr-cortex-m`) |
| `hal/x86_64` | `vtr::x86_64` | `<vtr/x86_64/...>` | `vtr::x86_64` (the project is `vtr-x86-64`) |

## Names that mean two things

A search for one of these finds unrelated things. Before naming a public type, run
`tools/check.py list NAME`; if the name is taken, pick another.

| Name | One | The other |
|---|---|---|
| `pool_stats` | `vtr::pool_stats`: buffer pools (`pools`) | `vtr::alloc::pool_stats`: allocator pools, other fields (`allocators`) |
| "pool" | buffer pools (`pools`) | allocator pools (`allocators`), coroutine frame pools (`coro`) |
| `address.hpp` | physical, bus and DMA addresses (`core`) | IP and MAC addresses (`async-io`) |
| `empty()` | "holds no storage" on `vtr::lease` | "size 0" on a slice |
| `secret` | `crypto::secret<N>`: copyable | `tls::secret<H>` (a `tls::secret_bytes`): move-only |
| `lease` | a buffer (`vtr::lease`) | a DHCP address lease (`dhcp6::lease`, `dhcp`'s lease store) |
| `time` | the library `libraries/core/time` (clocks, durations) | the area `libraries/time/` (timekeeping algorithms) |
| `gpio`, `pad_config` | the `gpio` library's concepts | `hal/rp2350`'s own `gpio` and `pad_config` |
| the web app | targets `web_app_*` | tests `m1_*`, the twin's namespace `m1_sim` |

## Libraries to come

A library is planned in [PLAN.md](../PLAN.md) and its phase files, not here; its
directory is created when work on it begins. Each library's README opens with what it
does.
