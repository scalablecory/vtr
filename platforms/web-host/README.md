# web-host

Composition roots for a web application file: `web::run<Api>(state...)`, declared by
`<vtr/web/app.hpp>`, whose body each host supplies, so the same file (one that defines
`vtr::platform::app_main()` and calls `run`) builds as a Linux process, a bootable UEFI
image and a simulated twin. `cmake/vtr-app.cmake`'s `vtr_app(NAME SOURCES DEPS)` picks
the host from the preset. Not a registry component: like `uefi-common`, its headers are
on the include path of the targets `vtr_app` makes, and `libraries/` never names it.

| Host | Include dir | Preset | What it wires |
|---|---|---|---|
| linux | `linux/include`, `linux/src/main.cpp` | linux-gcc, linux-clang (and the sanitizer presets) | io_uring kernel sockets; `--port N` (default 8080); SIGINT and SIGTERM stop it; the resolver's servers from `/etc/resolv.conf`; seeds from getrandom(2); the realtime clock as the router's wall clock (Date) |
| uefi | `uefi/include`, `uefi/src/host.cpp` | kvm-x86_64, qemu-aarch64 | entropy (RDSEED/RDRAND, RNDR), virtio-net on PCI with MSI-X, the native stack, DHCP, port 80, the console's boot timing and ready line; the resolver follows the lease's DNS server. An image with more services than a route table runs them on the same machine (`run_services`, below) |
| sim | `sim/include` | hosted presets (the `NAME_sim` library) | the native stack of a simulated host a twin test gives through `sim_host::environment`; `run` starts serving and returns |

`common/include/vtr/web_host/application.hpp` is what they share: the state objects kept
for the server's life, the router over them with `web::fetcher` bound after them only
when a route takes one (`web::binds_state`), and the server's settings. Each host names
`web::fetcher` as `web::basic_fetcher` over its own resolver, connector and timers. A
host with a wall clock passes it as the last state object (the Linux host's
`linux_host::realtime_clock`, a `web::wall_clock`), so responses carry Date; the UEFI
and simulated hosts have none and send no Date.

### The UEFI host's service sets

`<vtr/web_host/uefi.hpp>` is the UEFI machine and its hook for services beyond a route
table. `uefi_host::run_services<S>(args...)` brings the machine up (entropy, virtio-net,
a `net::sized_stack` of `S::stack_limits` or `default_limits`, DHCP, the console),
builds `S(machine&, args...)` once, and runs `S::run(stop)` beside the receive loop,
the DHCP client and the link watch. `S` may also declare `address_changed()` (after each
lease bound or given up), `link_changed(bool)` (after DHCP is told) and
`reports_ready = true` (it prints its own ready line). `S` binds its own sockets on
`machine::stack` (`listen_or_panic`, `bind_or_panic`) and reports from the machine's
NIC, DHCP client and pools. `web::run<Api>` is one such set (`route_services`: `Api` on
port 80); `examples/web-app/uefi.cpp` is another (mDNS, HTTP, the test services or HTTPS,
the counter dump). `vtr_app_uefi(NAME SOURCES DEPS)` (`cmake/vtr-app.cmake`) builds an
image on this host for a file that calls `run_services` itself.

## Files

- `common/include/vtr/web_host/application.hpp`: `application`, `handler_room`,
  `max_connections`, `server_config()`.
- `linux/include/vtr/web/app.hpp`: the Linux host's `run`, its fetch parts and pools.
- `linux/src/main.cpp`: `main` (`--port`), the signals, getrandom(2), the realtime
  clock, `/etc/resolv.conf`.
- `uefi/include/vtr/web/app.hpp`: the UEFI host's `run`, `route_services`,
  `lease_resolver`, `fetcher_for`.
- `uefi/include/vtr/web_host/uefi.hpp`: the machine, `start`, the console's DHCP host,
  `run_services` and its hooks, `listen_or_panic`, `bind_or_panic`.
- `uefi/src/host.cpp`: the machine's bring-up, the fetcher's parts, the run loop.
- `sim/include/vtr/web/app.hpp`: the simulated host's `run` and `environment`.

## Ownership and lifetime

The application's state objects are moved into the host's application object, which
lives as long as the server: the process (linux), the image (uefi, a function-local
static) or the environment (sim, which owns it on the heap and destroys it after the
test's stacks). Each request's arena is `http::default_arenas`' block: the head and
trailer budgets plus `handler_room`, 16 KB for a coroutine handler's frame (the
connector's and client's coroutines elided into it under Clang, `web_serve_test`'s
measurement) and what a fetch keeps (`fetch_config::max_body` and the fields), about
33 KB, from the default pool and, past its classes, the platform heap (4 MiB on UEFI).
`router_stats::no_room` stays 0 in the twin. A fetch's two buffers come from the
fetcher's own pool, not the server's. The UEFI machine keeps every object the NIC and
its transport refer to (the PCI device, the DMA mapper, its memory) for the image's life.

## Known hazards

- The UEFI host brings up virtio-net only: the Intel NICs and the GEM, which the web app
  selects by macro, are not hosts yet.
- The Linux host reads `/etc/resolv.conf` once at start; a change later is not seen.
- The Linux host's Date is checked at compile time only (the router has the clock); no
  ctest runs the Linux host's process yet.

## Not supported

- mDNS, TLS, `/stats`, a static address, IPv6: none is wired by a host for a route table
  (`web::run`). On UEFI a service set may run mDNS, TLS and `/stats` itself
  (`examples/web-app/uefi.cpp`).
- A service set that cannot bind its sockets: `listen_or_panic` and `bind_or_panic` panic
  (the stack is fresh, so it is a sizing bug) rather than return from `app_main`.
- aarch64-kernel, the Raspberry Pi boards and the constrained profiles: `vtr_app` builds
  nothing there.

## Verification

- `hello_web_twin` (`examples/hello-web`): the sim host on a simulated segment with DNS,
  an upstream and link faults.
- `hello_web_qemu`: the UEFI host in a network namespace with dnsmasq (DHCP and DNS),
  the routes, `/now`'s 200, 502 and 504, and the boot time; `hello_web_serve_uefi`: the
  same image through `tools/run.py`'s serve mode.
- The service sets: `examples/web-app`'s virtio-net UEFI images run on this host, so
  `m1_uefi` (`_shipped`, `_idle`), `m1_uefi_https` (`_shipped`), `interop_uefi` and
  `run_serve_uefi` test `run_services`, its address and link hooks and the ready line a
  set reports itself.
- The Linux host: `hello_web` run by hand on this machine (GET /, /items/2, /now through
  the system's resolver); no ctest yet. Its `run` asserts at compile time that the
  router has the realtime clock (Date).
