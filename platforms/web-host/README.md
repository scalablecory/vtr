# web-host

Composition roots for a web application file: `web::run<Api>(state...)`, declared by
`<vtr/web/app.hpp>`, whose body each host supplies, so the same file (one that defines
`vtr::platform::app_main()` and calls `run`) builds as a Linux process, a bootable UEFI
image and a simulated twin. `cmake/vtr-app.cmake`'s `vtr_app(NAME SOURCES DEPS)` picks
the host from the preset. Not a registry component: like `uefi-common`, its headers are
on the include path of the targets `vtr_app` makes, and `libraries/` never names it. It is
a header set in `cmake/registry.json`, tested by `examples/hello-web`: `tools/check.py
gate web-host` runs this README's release scans and hello-web's tests.

Names: include `<vtr/web_host/...>` (`common/include`, `linux/include`, `uefi/include`,
`sim/include`), namespace `vtr::web_host`.

Untrusted input: none of its own (the network's input is parsed by the libraries it composes, each fuzzed there; the Linux host reads only the kernel's netlink messages and the local `/etc/resolv.conf`).

Footprint gate: `hello_web_footprint_ntp`, `hello_web_footprint_stability`, `hello_web_footprint_metrics`, `hello_web_footprint_live_log`, `hello_minimal_footprint_no_ntp`, `hello_web_footprint_h3`, `hello_minimal_footprint_no_h3`.

| Host | Include dir | Preset | What it wires |
|---|---|---|---|
| linux | `linux/include`, `linux/src/main.cpp` | linux-gcc, linux-clang (and the sanitizer presets) | io_uring kernel sockets; `--port N` (default 8080); `--interface IF` (mDNS's; default: the default route's); `--arena-page BYTES` (the request arenas' page size; default 4096); `--dns-timeout-ms MS` (the resolvers' first-round wait, web::ntp's and the fetcher's, 10 to 60000; default dns::config's 2 s); `--h3-connections N` (web::h3's QUIC connections at once, 1 to 1000000; default the option's); SIGINT and SIGTERM stop it, after 5 s at most for a client of HTTP/1.1 that takes no answer; RLIMIT_NOFILE raised to its hard limit, and exit 2 when that cannot hold the connection limit, two listeners, each listener's multishot accept queue (the connection limit and one more) and 64 more; the resolver's servers from `/etc/resolv.conf`; seeds from getrandom(2); the realtime clock as the router's wall clock (Date) |
| uefi | `uefi/include`, `uefi/src/host.cpp`, `uefi/src/virtio_nic.cpp` | kvm-x86_64, qemu-aarch64 | entropy (RDSEED/RDRAND, RNDR), the NIC on PCI with MSI-X (virtio-net for `run`; a service set may name an Intel NIC), the native stack, DHCP, port 80, the console's boot timing and ready line; the resolver follows the lease's DNS server. An image with more services than a route table runs them on the same machine (`run_services`, below) |
| sim | `sim/include` | hosted presets (the `NAME_sim` library) | the native stack of a simulated host a twin test gives through `sim_host::environment`; `run` starts serving and returns |

`common/include/vtr/web_host/application.hpp` is what they share: the state objects kept
for the server's life, the router over them with the NTP clock bound after them with
`web::ntp` (`clock_for`), then the host view `web::host_view` with `web::stability` or
`web::metrics` (`view_for`: the hooks a handler reads the stability record and the
counters through, set by the host once its parts are built; decision 0116 amendment A1),
and `web::fetcher` bound last only when a route takes one (`web::binds_state`), and the
server's settings. An unselected fetcher is replaced by `no_fetcher` before forming the
concrete application type and constructor pointer, so even retained constructor symbols
name no resolver or client. Selected fetchers keep their concrete type. Each host names
`web::fetcher` as `web::basic_fetcher` over its own resolver, connector and timers. A
handler names `web::fetcher` in an application without `web::ipv6` and `web::fetcher6` in
one with it: on the UEFI and simulated hosts `web::fetcher6` is a second type, its
resolver asking AAAA and A over a dual-stack socket from the lease's server (mapped) and
DHCPv6's (`listed_resolver`), its `dns::connector` over dual-stack TCP, so an image
without `web::ipv6` holds none of it; `web_host::fetcher_of_set` refuses `web::fetcher6`
without `web::ipv6`, and `web::fetcher` with it, at compile time. On Linux both names are
one type (below). With `web::ntp` (below) the NTP clock, `web::wall_clock`, is the Date
source on every host, and no Date is sent until it is set. Without it the Linux host
passes its realtime clock as the last state object (`linux_host::realtime_clock`, a
`web::date_source`), so responses carry Date; the UEFI and simulated hosts have none and
send no Date.

Each host also names `web::error_page`, the error page an application opts into by passing
it among its state (decision 0105): on the Linux and simulated hosts over
`web_host::hosted_symbols`, which names and classes a trace's frames from the name table
appended to the program's file after its link (`vtr_trace_names`, run by `vtr_app`'s
TRACES on the Linux process and by a twin on its test binary; decision 0107 item 10a, read
by throw-trace-linux's `appended_names`), and the frames it does not hold (the shared
libraries') with dladdr; `strip` or `objcopy` drops the appended table, and the page then
names by dladdr alone and marks no class; in the image over `web_host::image_symbols`
(decision 0107 item 10), which names frames and types, and classes frames as the
application's or the platform's (item 10a), from the image's embedded name table
(`TRACE_NAMES`: passing the page is what puts the table in the image, 48 KB in hello_web)
and prints the page's `image:` line (build id and load address) for
`tools/symbolize/symbolize.py`. Behind the names, in both, lies a table of the
application's own calls (927 bytes in hello_web), also of the functions that the compiler
inlined: each one's file and line and the text of that source line, which the page shows.
`web::error_page_without_source` is the page without that text: the program then holds
none of it. A host runs one executor, so the page passed to `run` is one object, and a
handler that takes it (`web::error_page&`) may change its `shown` and `source_lines` for
the failures after it. An application passing the page is built with
`vtr_app(... TRACES)`: every build of it links throw-trace's capture, and the Linux
program is linked with exported symbols, which only such an application asks for (they
made a hello-web build with HTTPS 940 KB larger in text); a twin that shows names sets
ENABLE_EXPORTS on its executable.

### Host options

An application asks the host for more than the table on its HTTP port by passing options
among its state, in any order (decision 0104): each is a type (`web::host_option`, a
static `web_host::option_needs needs`), declared with the host's part for it by a header
the application includes only when it asks, so one that asks for none links none of their
code. Each host has one `run`; `web_host::split_options` (`options.hpp`) separates the
options from the state.

| Option | Header | What the host does | Hosts |
|---|---|---|---|
| `web::https{.credentials = ...}`, `web::https{}` | `<vtr/web/https.hpp>` | the table on HTTPS too, on given credentials or a self-signed certificate made at start (below) | all |
| `web::h2{}` (with `https`) | `<vtr/web/h2.hpp>` | HTTP/2 beside HTTP/1.1 on HTTPS, by ALPN (below) | all |
| `web::h3{}` (with `https`; `.connections`, 4; `.buffer_bytes`, no limit) | `<vtr/web/h3.hpp>` | HTTP/3 over QUIC on UDP at the HTTPS port, the same table, announced by `Alt-Svc` on TCP (below) | all |
| `web::mdns("vtr")` | `<vtr/web/mdns.hpp>` | answers for vtr.local, DNS-SD `_http._tcp` (`_https._tcp`), probes again after a carrier change, the ready line once announced, and again after a conflict's rename; with `https` the leaf must cover vtr.local; with `ipv6` AAAA records too, on both groups | all |
| `web::ipv6{}` | `<vtr/web/ipv6.hpp>` | dual stack (decision 0108 item 29, below): SLAAC, stateless DHCPv6 for DNS servers, one dual-stack listener per port, NTP and its lookups over either family; on Linux the listeners, NTP and fetches over either family, resolv.conf's servers of both (the OS owns the addresses; decision 0108 item 33) | all |
| `web::link_local{}` (`.after`, 10 s) | `<vtr/web/link_local.hpp>` | an IPv4 link-local address (RFC 3927, decision 0112, below) when no lease has come for `.after`, dropped when one arrives; DHCP keeps trying with the BROADCAST flag set; on Linux nothing (the OS owns the addresses) | all (UEFI: `vtr_app(... LINK_LOCAL)`) |
| `web::test_services{}` | `<vtr/web/test_services.hpp>` | TCP discard (9) and chargen (19), `bulk_sessions` each, on connection slots of their own; on Linux the run refuses to start (exit 1, the reason on stderr) without the right to listen on them | all |
| `web::ntp("pool.ntp.org")` | `<vtr/web/ntp.hpp>` | the time from NTP (decision 0108 items 8 to 12): up to `.servers` (4) sources from the name as a pool, replaced when unreachable, refused or unselected (`ntp::pool`), polled by `ntp::full_client` on one UDP socket, disciplining `web::wall_clock` (a handler's state, the router's Date); `.holdover_s` (1 day) | all |
| `web::stability{}` (with `ntp`) | `<vtr/web/stability.hpp>` | the NTP service keeps each slew's offset as a phase sample and ADEV, MDEV and TDEV over eight octave averaging times (decision 0116), which `web::stability_json` answers through the host view | all |
| `web::metrics{}` | `<vtr/web/metrics.hpp>` | the host's counters at `/metrics` as one JSON document (decision 0116 amendment A1): uptime, the HTTP server's and the router's, the handler's answers by HTTP version and status class (`request_counter` on the served handler; HTTP/3's in a row of its own, amendment A6), the TLS part's with `https`, HTTP/3's service's with `h3` (`fill_h3`), and the native stack's IP and TCP (UEFI and the twin; not Linux, whose kernel owns them), the DHCP client's (UEFI, the only host that runs one), the mDNS responder's with `mdns`, and the memory gauges (amendment A3: the page heap's pages where the build has one, the default pool's chunks, each of the host's buffer pools, listed once at start in a `pool_registry` only this option builds, and the request arenas), and with `zoned_display` and a display the paint task's frames and its longest and mean frame (`fill_display`: UEFI, the only host with a display), which `web::metrics_json` answers through the host view | all |
| `web::event_log{}` (`event_log_at<level>`; `event_log_levels{}.with(category, level)` for levels that change while it runs) | `<vtr/web/log.hpp>` | logs each request, DNS lookup, TLS handshake, NTP query, mDNS claim, upstream fetch and lease as an operation (its start, its steps and its end, tied by id and under its parent: decision 0244), and the carrier's changes (below); what a live operation waits on, with its timer's deadline (amendment A4: on UEFI the lease's wait for an offer, an answer or the address check's and renewal's timers; with `mdns`, on every host, the claim's probe interval; the NTP part's lookups, each server's answer with the resolver's deadline, the fetcher's not), an aside that `/log` and the display show and the console does not, one per wait, whose end the operation's next record writes | all |
| `web::live_log{.records = 64}` | `<vtr/web/live_log.hpp>` | with `event_log`, the log's lines as server-sent events at an events route of `web::log_stream` (decision 0116 amendment A2): one ring of `records` lines formatted as the console colours them, a position per stream, a stream that falls behind the ring sent one `dropped` event with how many it skipped; the logger never waits | all |
| `web::zoned_display{config}` | `<vtr/web/zoned_display.hpp>` | with `event_log`, the display drawn as canvas's zoned sink instead of a text grid: a status bar (with the core's busy share: the run loop times its idle waits), a waterfall of the last seconds with a lane per category, zones of evolving operations (an activity ring, then a check or a cross); the console says `display: WxH, zoned, scale S, N lanes, zones W:W:W`; with the config's `scan_code`, a QR code of `http://` and the leased IPv4 address in the waterfall's corner (encoded again when the lease changes; with `ipv6` and no lease, of the global or ULA address in brackets; none with no address), captioned with the name mDNS answers for now (with `mdns`), and the line ends `, code W` (the corner's width); the boot's steps as `boot` records, each at the instant it happened (the platform ready with its memory, the NIC up, the listeners, the first address, with `ntp` the clock synchronized), asides that `/log` and the display show and the console, which printed those steps already, does not: one each per boot | UEFI (no display elsewhere) |
| `web::connection_limit{N}` | `<vtr/web_host/options.hpp>` (every `run` includes it) | serves N connections at once over every port; without it 32, and on Linux as many as there are descriptors for (below); 0 panics | all |

```cpp
return web::run<api>(store{}, web::mdns("vtr"));
```

The NTP service is one class on every host (`ntp_service.hpp`): the client, the pool over
`dns::named_pool` and the clock, which reads the host's monotonic timer clock through one
function pointer; it never sets a system clock. Each host gives it a resolver of its own:
the environment's DNS server in the twin, the lease's on UEFI, /etc/resolv.conf's on Linux
(its IPv4 servers, or with `web::ipv6` those of both families). On UEFI and in the twin
the client and the pool start once a lease (or DHCPv6) names a DNS server: the part waits
for the host's `address_changed` and `ipv6_changed` hooks (`hook_signal.hpp`), not on a
timer, so it takes no wakeups before the lease. The twin's lease is
`environment::address_changed`, after the test changes the stack's address and
`dns_server`. The association events and adjustments go to the service's counters
(`ntp_events`), not yet to the event log (`web::event_log`).

`web::ntp("pool.ntp.org", {.local = "time.home.arpa"})` also resolves one additional
hostname, reserving one association for its first address and filling the remaining
associations from the pool. Both participate in the same NTP selection and combination.
A failed name leaves the other usable. The additional hostname must outlive the host,
is validated at compile time, and requires at least two configured server slots.
It uses the configured DNS server; it does not perform multicast DNS discovery.

The label of `web::mdns` and the names of `web::ntp` are checked at compile time
(`consteval`). On a host with the native stack the stack's tables are the host's own plus
every option's `needs`, its connection table the connection limit plus theirs (below), so
an option's sockets always bind. Each
host defines its parts in `<vtr/web_host/host_https.hpp>`, `host_mdns.hpp`,
`host_ipv6.hpp` and `host_test_services.hpp`; the UEFI and sim ones wrap the native-stack
parts in `common` (`native_mdns.hpp`, `native_ipv6.hpp`, `native_test_services.hpp`), and
every host's mDNS part shares `mdns_reports.hpp` (the advertised ports, the event log's
observer). The Linux host's parts are its own (decision 0108 item 30): `host_mdns.hpp`
runs the responder on a kernel UDP socket on port 5353, shared with avahi by
`SO_REUSEADDR` (dual-stack with `web::ipv6`, joined to ff02::fb too), every datagram with
TTL and hop limit 255, on the interface of `--interface IF` or of the first default IPv4
route. The OS owns the addresses, so the part reads them
(`linux/.../detail/interface.hpp`: the route from /proc/net/route, IFF_RUNNING and the
IPv4 address and mask from getifaddrs, the usable IPv6 addresses from /proc/net/if_inet6)
at start and again on each rtnetlink message about links, addresses or IPv4 routes, never
on a timer: a new interface gets the group memberships, any change wakes the responder,
and a link that runs again makes it probe again. No interface is a notice on stderr
("mdns: no default route (--interface IF names one): vtr.local waits for an interface"),
not a refusal; the ready line, `serving on http://vtr.local:8080/` (and the HTTPS one),
comes when the name is first served, and fresh lines by the new name when a conflict
renames it (`serving on http://vtr-2.local:8080/`). With `web::https` the self-signed leaf
names `<label>.local`, and given credentials must cover it. `host_test_services.hpp`
serves discard and chargen with `serve_bulk` on io_uring listeners, buffers from the
connection pool; when a port cannot be listened on, run writes "test services: cannot
listen on port 9 (discard): ..." (naming CAP_NET_BIND_SERVICE for EACCES) and returns 1.
Its `host_ipv6.hpp` is the option alone: with it the run makes each port's listener one
dual-stack io_uring socket (`uring::tcp6_listener` on the unspecified address, IPv4
clients seen mapped), prints the `[::1]` serving lines beside 127.0.0.1's, and names ::1
in its self-signed certificate.

### IPv6

With `web::ipv6` the native stack has an IPv6 address table (`web::ipv6::addresses`; none
without it) and an RFC 7217 stable secret drawn from entropy (per boot on UEFI, which
keeps no storage; from the environment's seed in the twin). The part (`native_ipv6`) runs
the stateless DHCPv6 client (`dhcp6::client`, RFC 8415 18.2.6, its mode from the router's
M and O flags) and reads the usable addresses and DHCPv6's DNS servers once a second (the
stack has no hook for an address change): each change is logged (`IPv6 address`,
`DHCPv6 DNS server`), printed on the UEFI console, and passed to the parts that read it
(`use_ipv6`: the NTP part's servers, the status line) or watch it (`ipv6_changed`: the
mDNS responder, which probes and announces again with its AAAA set). The HTTP and HTTPS
listeners are dual-stack (`tcp6_listen`), one per port, IPv4 clients seen as mapped
addresses. The NTP part's resolver asks over a dual-stack socket the lease's server
(mapped) and DHCPv6's (`listed_resolver`), and its pool takes AAAA records before A
(`dns::named_pool`); on an IPv6-only link its first lookup waits for DHCPv6's server. The
status line shows the IPv4 address, or without one the first global IPv6 address.

On Linux the OS owns the addresses and the routes; `web::ipv6` makes the listeners
dual-stack (above) and moves NTP and fetches to IPv6 too (decision 0108 item 33). The
resolvers then ask every `nameserver` of /etc/resolv.conf in order, an IPv4 one at its
mapped address over the dual-stack sockets (link-local ones skipped), and the NTP pool
takes AAAA records before A. The fetcher is dual-stack on every Linux run (`web::fetcher6`
is `web::fetcher` there), the kernel's sockets costing it nothing: its lookups
(`fetch_resolver`) ask AAAA only with `web::ipv6`, and its `dns::connector` races them as
RFC 8305 says: both lookups at once, the addresses sorted with the families interleaved,
IPv6 first, a new attempt every 250 ms while earlier ones are still out, the first
connection winning (dns's README). Without `web::ipv6` both stay on IPv4: resolv.conf's
IPv4 servers, A records alone.

### IPv4 link-local addresses

With `web::link_local` the part (`native_link_local`) waits `.after` with no lease, from
the start or the loss of a lease, then runs `linklocal::agent` on the stack: a 169.254/16
address probed, announced and bound with prefix length 0 (every destination on the link),
replaced when another host takes it. A lease, which the part tells from its own address by
the interface's address leaving 169.254/16, stops the agent and replaces the address;
losing the lease starts the wait again. Each address the part binds or drops reaches every
part's `address_changed`, as the host's lease hook does (mDNS announces it, HTTPS reissues
its leaf). On UEFI the console prints `link-local address A at T ms since power-on` (or
`link-local address A lost to a conflict`, `... given up for a lease`, `... given up`),
the NIC is attached through `linklocal::broadcast_link_local_arp` (ARP from a link-local
address goes as broadcast, RFC 3927 2.5), the stack's address-lost hook goes to the agent
while it holds the address and to the DHCP client otherwise, and the image's DHCP host
(`link_local_dhcp_host`, the type `option_services` names as its `dhcp_host` when the
set has `web::link_local`, so the machine is built on it; the part refuses to compile on
any other) has the client set the BROADCAST flag while it holds no lease, so a server's
offer reaches a host whose address is link-local. The twin has no DHCP client:
`environment::address_changed` after the test changes the address is its lease, and
`environment::link_local` its part.

### The connection limit

`web::connection_limit{N}` (decision 0113 item 15) is the connections a host serves at
once over every port. Without it the Linux host serves as many as the process may have
descriptors for, and every other host `web_host::default_connection_limit` (32). A further
plain connection gets 503 with `Retry-After` and is closed, a TLS one is closed. With
`web::https` each port keeps `reserve_for(N)` of them. It has no ceiling of its own: on a
native stack (UEFI, the twin) the TCP connection table holds N and each option's own
connections (`stack_limits_for`), its slots and the pools taken as connections come.
Where it is set:

- UEFI: in the application's `run` call
  (`web::run<api>(store{}, web::connection_limit{256})`); the image reads no start-up
  options, so the call is the configuration. At boot the image prints its limits and the
  memory they imply at worst, beside the RAM the firmware's map gave:
  `limits: 32 connections, request head 8192 bytes; at worst ... KiB (tables of 48 TCP connections ... KiB, TCP buffers ... KiB, HTTP ... KiB, bodies ... KiB, TLS ... KiB, HTTP/3 ... KiB) of ... MiB of RAM`,
  and a second line when the worst case is past the RAM. Such a configuration is reported,
  not refused: memory is taken as connections come, and past what it holds a connection is
  refused as back-pressure (a SYN dropped or answered with a cookie, a 503). "bodies" is
  each connection's body pulled whole at http's `max_body` (an application whose router
  has a body route), four times over (`pulled_body_bytes`: a chunked body's span doubles
  and leaves its copies in the arena). "HTTP/3", printed only with web::h3, is its QUIC
  connections with every ring in use, or as many as `web::h3::buffer_bytes` allows
  (`h3_service::most_bytes`). Not counted, since no constant bounds them: a handler's coroutine frames and what it allocates from the request's arena, and
  HTTP/3's datagram buffers and request streams.
- Linux: the same option; the kernel owns the TCP tables. `hello_web_services_linux` (the
  plain server) and `hello_web_events_linux` (the HTTPS budget) hold a limit's connections
  and see the next answered 503. The ring's completion queue is sized for twice the limit
  (`uring::ring::init`), and a limit that needs more descriptors than RLIMIT_NOFILE's hard
  limit allows ends the process at its start (exit 2). Without the option nothing is
  reserved: the host raises the soft limit to the hard one and serves that many less 130
  (64 for its own files and sockets, 64 on which newcomers are told 503, two listeners);
  `ulimit -Hn` says how many that is, often 1,048,576 or 524,288. Memory is taken as they
  come. `hello_web_many_linux` holds 3,000, all with a request at the same moment, and
  then, with 300 descriptors, 170 while a burst of 400 more is told 503.
- The twin: `environment::connections` replaces the application's.

### HTTPS

```cpp
static const std::span<const std::byte> chain[] = {leaf_der, intermediate_der};
return web::run<api>(web::https{.credentials = web::tls_credentials(chain, key)}, store{});
```

Both views come out of the two PEM texts that an authority's client writes, also in an
image that holds them as constants, with `x509_crypto::server_credentials`: after its
`read`, `web::tls_credentials(mine.chain(), mine.key())` takes them. The object must
outlive the server, and so must a list that you make yourself: one that ends with the line
doesn't compile (`host_https_temporary_chain_*`).

The one route table is then served on the host's HTTP port and on `https::port` (443; the
Linux host's `--https-port N`), from one router under one connection budget (decision
0103). `web::tls_credentials` (the chain, DER, leaf first, and the leaf's P-256 scalar)
has no default; the host builds the signer, refuses a key that is not the leaf's (a
panic), and instantiates the server's HMAC-DRBG from its entropy: getrandom(2),
RDSEED/RDRAND or RNDR, the environment's seed in the twin. The server is
`web_host::https_server` (`common/include/vtr/web_host/https.hpp`): two accept loops, the
budget (the connection limit over both ports, `reserve_for(limit)` guaranteed to each:
`listener_reserve`, or a quarter of a smaller limit; `limit_connections`), a TLS slot per
connection taken from the request arenas' heap when it is admitted and given back, wiped,
when it ends and the system has let go of its last read (a refused one closes the
connection, counted in `slot_refusals`; decision 0113), the handshake deadline, a
connection whose coroutine frame is refused failing alone (a plain one answered with the
busy 503, a TLS one closed, a served one ended; counted in
`http::server_stats::frame_refusals`, decision 0124), HTTP/1.1 without `web::h2` (no ALPN
offered). An application that does not include `<vtr/web/https.hpp>` has no TLS code. A
composition that serves more than a route table uses the server through the UEFI host's
set (below) or itself (`examples/web-app`'s other compositions), and on Linux the file
credentials of `linux_tls.hpp`.

An optional `Reports::handshake_error(errc, stopping, has_alert, alert, from_peer)` hook
records a thrown handshake failure or its cancellation result before connection cleanup.
It must be `noexcept`; a throwing hook is rejected at compile time. Hosts whose reports
omit it compile no callback work or storage. The Linux M1 demo selects a bounded reporter;
the ordinary hosts keep their existing report types.

```cpp
return web::run<api>(web::https{}, web::h2{}, store{}, web::tls_identity{});
```

Without credentials (decision 0108 items 18 and 19) the host makes a P-256 key from the
same entropy at start and a self-signed leaf over it (`web_host::self_signed`,
`self_signed.hpp`, written by x509's `issue`): commonName the mDNS label (or `vtr`), a
dNSName `<label>.local` with `web::mdns`, and the host's address as an iPAddress (the
lease on UEFI, reissued after each lease bound or given up; the stack's in the twin;
127.0.0.1 on Linux, and ::1 with `web::ipv6`). Each host prints the certificate's SHA-256
fingerprint and the key's pin (`sha256//...`, curl's `--pinnedpubkey`) on its console
(UEFI's serial, Linux's stdout), and points a `web::tls_identity` state the application
passes at them, so a route can serve them: `web::tls_identity_page` is that handler
(`sha256 FINGERPRINT` and `pin PIN` lines; hello-web routes it as `/cert`). With
`web::ipv6` the leaf also names the usable IPv6 addresses, and is reissued on the same key
when they change. With `web::mdns` it follows the name the responder answers for: after a
conflict renames it (RFC 6762 9, `vtr-2`), the leaf is reissued naming `vtr-2.local` (the
mDNS part's `watch_names`, a `name_watch` its observer calls at each state change, which
the set or `run_with` points at the HTTPS part's `named`; with `self_signed::rename`), and
the console prints the new fingerprint. A reissue writes the other of two buffers and then
points the chain at it: a handshake reads the chain only in the synchronous step that
answers its ClientHello (`tls::server`'s `answer`), so none in flight sees it change. The
choice is the option's type: `web::https` is a template over its credentials, so
`web::https{}` deduces `https<self_signed_credentials>` and
`web::https{.credentials = ...}` deduces `https<tls_credentials>`; hosts find either by
its `serves_https` flag (`web_host::https_of`), and a part given credentials holds and
calls nothing of the self-signed identity (about 9.4 KB of the web-app's TLS image on
kvm-x86_64, 8.3 KB on qemu-aarch64, before the change; `m1_footprint_uefi_tls` forbids it
there).

With `web::h2{}` (decision 0108 item 14; `https_h2.hpp`, `h1_h2`) the server offers ALPN
`h2` then `http/1.1`, serves a connection that chose `h2` with `http2`'s server (the same
handler: one table for both versions, coroutine routes included) and any other with
`http`'s; a client offering only other protocols gets `no_application_protocol`. The
HTTP/2 server takes HTTP/1.1's config: its name, limits and timeouts, and as its
`request_timeout` (a request's whole receipt) HTTP/1.1's `head_timeout` plus
`body_timeout`, so a client that keeps a stream open with a frame now and then is
answered 408 when an HTTP/1.1 one would be, and as its `window_timeout` HTTP/1.1's
`write_timeout`, so a response whose window the client keeps closed is reset when an
HTTP/1.1 send the client does not take would fail. An HTTP/2
connection takes its buffers from the host's connection pool, as HTTP/1.1's do: its input
(a frame longer than the buffer comes in pieces), its output while it has something to
send, and its request bodies: a router with a body route pulls each body as its DATA
arrives (`http::pulling_handler`), each stream holding at most
`http2::server::body_buffers` plus one, its window reopened only as the router reads; any
other handler's body is one buffer, at most `max_request_buffers` at once. Its limits
(streams, windows, `max_body`), not a pool of its own, bound what it holds. A dry pool is
answered at once (decision 0124): the connection closes (`h2.no_buffer`) or the stream is
refused. The most one connection held is `h2.buffers_peak`. Its connection storage
(`h2_streams` streams) comes from the default pool with the connection's frame.

With `web::h3{}` (decision 0125 item 8; `https_h3.hpp`, `h3_service`, `h3_side`) the HTTPS
part also binds UDP at its port (dual-stack with `web::ipv6`) and serves the same handler
there with `http3::server` over `quic::driver`, ALPN `h3`, on the same credentials (a
self-signed leaf's reissue included), under one `when_all` with the TCP server, with the
host's `server_name`, `limits.max_body` (413 past it) and `body_timeout` (408). Both the
TCP server and QUIC's TLS sessions then run over `tls_quic_provider`
(`tls::with_quic_option`, decision 0217), so the image links one `tls::server`; without
`web::h3` the TCP server keeps `tls_provider`. Its `.connections` slots (`h3_storage`
each, `h3_service::slot_bytes`, which counts `h3_closed_per_connection` records of closed
connections per slot: a closing connection's slot then serves a new client while its
record answers the old one) are one block taken from the request arenas' memory while it
serves (the Linux host's `--h3-connections N` replaces the count): a refused block leaves
HTTP/3 unserved and unannounced and counts `slot_refusals`. A slot holds a connection's
records only. Its handshake's buffers and TLS session (until the handshake is confirmed),
an 8 KiB ring for each direction of a stream while bytes lie in it (`h3_ring`), and the 32
KiB ring in which an answer longer than that goes on (`h3_send_ring`) come from pools that
hold nothing at first (`h3_buffers`), so an idle connection holds none of them. What all
connections' buffers may take together is `.buffer_bytes`, a quarter of it for handshakes;
unset, the memory there is decides. Without memory for its handshake a new client is asked
to prove its address (a Retry) and is refused if there is none then either, an answer is
reset, and a connection that has held a ring for 10 s without progress closed for one that
needs it (`h3.quic_gave_way`). A client past the slots is refused at once, but some try
again by themselves: curl gives up after a minute. Its datagrams come from a
`paged_buffer_pool` of its own (listed for `/metrics` as `h3 datagrams`), its responses
from the host's response pool, a dry one answered 503 at once. `Alt-Svc` (decision 0108
item 17; `alt_svc.hpp`, `announced_handler`, through `http::fielded_handler`'s
`always_fields`): TCP at the HTTPS port announces `h3=":PORT"; ma=86400`, the plain port
every TLS alternative (`h3=":PORT"; ma=86400, h2=":PORT"; ma=86400` with `web::h2`),
HTTP/3 itself nothing; an HTTP/2 connection at the HTTPS port also gets
`h3=":PORT"; ma=86400` in one ALTSVC frame on stream 0 (RFC 7838 4), for the first
request's origin (`h3_announced_handler`, `http2::alt_svc_handler`), never on the plain
port. A host with `web::h2` and no `web::h3` announces `h2=":PORT"; ma=86400` on the plain
port alone (`h2_alt_svc`, `serve_announcing_h2`); one with neither announces nothing, so a
client is never sent to a version it does not serve. Each host specializes `h3_side_of` in
its `host_h3.hpp`: the simulated host's binds the stack's UDP and seeds from the
environment, Linux's binds an io_uring socket (`--https-port`), asks the kernel to hold 4
MiB of datagrams on it while the server is busy, prints a line with the setting
(`net.core.rmem_max`) when the kernel holds less, and `serving on h3://...`, UEFI's is a
static over the image's entropy that panics when the port cannot be bound.

### The event log

`web::event_log` (decision 0108 items 23 to 26 and 28) builds a `log::logger` with the
host's sinks and reports to it through `web_host::host_events` (`event_log.hpp`): each
request with its peer's address (a mapped IPv4 one as IPv4), its status and time
(`logged_handler` around the application's handler, which asks the servers for the peer:
`http::peer_handler`; info below 400, notice for 4xx, warning for 5xx, error when the
handler threw; a request an events route streams is reported when its stream ends, with
its peer too: `http::peer_streaming_handler`, on HTTP/1.1, HTTP/2 and HTTP/3), HTTP/1.1 on
the HTTPS port named "HTTP/1.1 TLS" (HTTP/2 and HTTP/3 are over TLS alone), the line
fitted to a 100-column console with an IPv6 peer by cutting a long method and then the
path (`request_line.hpp`); on the native stack a request ends when its response's last
byte is sent (on HTTP/2 each stream's own, told by the server's `response_written`; over
TLS the last byte of the record holding it, which the TLS stream's pump hook places: a
response sealed into one record with the next's first bytes ends with that record, the
client unable to read it sooner), with a "sending" step when it waits for more than the
end of the stack's turn (the window, the device's queue), an "acked at" record after its
end when the peer acknowledges that byte (a Linux socket's kernel takes the
acknowledgments, so there is none there), an aside that
`/log` and the display show and the console leaves out (`log::site::aside`), a quiet
status (the display's state of its line) "streaming" for a streamed request and "reading
body" for a pulling route's request with a body (`request_step`), and each server
connection is an operation, the parent of its handshake and requests (`delivery.hpp`,
decision 0244 A1; a Linux socket's request ends at its write); each HTTP/3 connection is
one too ("QUIC client {peer}", to its closing or draining), the parent of its QUIC
handshake and requests, and an HTTP/3 request ends when the packet carrying its response's
FIN went to the socket, on every host (`h3_handshakes.hpp`); each DNS answer of the NTP
service's and the fetcher's resolvers (`reported_resolver`, `lease_resolver`), each TLS
handshake and its failure (an HTTP/3 connection's too, from its first Initial to its
confirmation or close, `h3_handshakes.hpp`), the NTP pool's sources added and replaced,
each source's state change and kiss, each step and slew of the clock, each mDNS state
change and before it the change of addresses that caused it, as every address the
responder now advertises, a line each, numbered, with those gained marked, then a line per
address lost ("vtr.local advertises A (1 of 2)", "vtr.local advertises B (2 of 2, added)",
"vtr.local no longer advertises C"; "advertises no address" when none is left; all at
warning when one was lost; the responder's observer, `native_mdns.hpp`), each address a
field of its own so none is cut, the lines logged whole or not at all
(`log::logger::room`), with `web::link_local` (UEFI and the twin) each change of the
link-local address ("link-local address A bound", "given up for a lease", "given up", and
a warning for "lost to a conflict"), and on UEFI the lease and the carrier. The sinks: on
Linux the console on stderr, coloured on a terminal unless `NO_COLOR` is set, written
without ever blocking the server (`fd_out::never_blocking`: a reader that stalls costs
dropped lines, counted and noted in the log once it reads again; the host ignores SIGPIPE,
so a reader that goes costs the same); on UEFI the serial console coloured and paced
(`log::paced_console`: it writes what the UART's FIFO takes and suspends while it is full,
so a line never holds the only core for its transmit time) behind a queue of its own
(`log::queued_sink`, the option's `console_records` from the page heap, 64 unless set,
sent by its task beside the drain; a count the option's `valid()` refuses, 0 or one whose
bytes a `size_t` cannot hold, gives no queue and a console line that says so): the drain
gives the display and the live feed every record at once, and only the console, at 115,200
baud, falls behind a burst, dropping its own lines and saying how many ("dropped N
records: this sink fell behind"); and the GOP display when the firmware gives one
(`text_grid::log_sink`, with a status line of the address, the time, requests, the clock's
offset after the last NTP adjustment and the server it was made from, and a recent
kiss-o'-death (`status_line.hpp`; the server and the kiss as the grid's columns allow;
only a host with `web::ntp` keeps them), painted at most once per 50 ms, a bounded pass at
a time); in the twin a `log::recording_sink` the test reads through `environment::log`.
Each line's time is UTC once web::ntp's clock is set (`HH:MM:SS.mmm`), on every sink that
shows one, and the status line's time likewise (`HH:MM:SS UTC`): the NTP service reports
the clock's UTC after each adjustment (`ntp_wall_time`). Before that, on a host whose NTP
part seeds the clock from an RTC (the UEFI and simulated hosts), the RTC's time, marked
approximate (`~HH:MM:SS.cc`, `~HH:MM:SS UTC`; `ntp_rtc_time`, decision 0108 amendment A4);
the uptime `+S.mmm` with neither. The mark is chosen at compile time
(`host_events<..., true>`, `console_sink<Out, true>`, `text_grid::marked_log_sink`), so a
host without web::ntp builds the plain sinks. `dns`, `http`, `ntp`, `mdns` and `tls` do
not depend on `log`: each part that reports takes a `Reports` parameter (`reports.hpp`):
`no_reports`, whose calls are empty, or `events_reports`, a pointer to the host's
`host_events`, which the host sets once every part is built (`report_to`). An application
without the option has no log code and no report calls. The exception is the fetcher,
whose type handlers name: its resolver holds a `dns_hook` (a function and its context),
null in a program without the log, so a program that fetches without the log pays one null
check per lookup. Its fetcher carries a `web::fetch_hook` on the Linux and simulated
hosts, unset without the log (one test per get); a UEFI image chooses the type as it is
built, the hook with `EVENT_LOG` (which defines `VTR_WEB_HOST_EVENT_LOG`), else none, no
field and no test (`uefi_routes.hpp`'s size assertions hold the hookless fetcher and the
connectors to their references, settings and counters). `vtr_app(... EVENT_LOG [DISPLAY])`
links `log` (and `log-linux`, `text-grid`) and the display's entry.

What takes time is a `log::operation` (decision 0244): a request (its start when its head
has come, its end with the status), the fetcher's get (under the request whose handler
took a `web::cause`, a step when it connects; its lookups under it), each DNS lookup, TLS
handshake (under its connection, as the connection's requests are), NTP query,
mDNS claim (probes and announcing as its steps; failed when the address goes, cancelled
when it probes again) and the DHCP exchange (from `dhcp::client`'s `state_changed`). The
start line shows `>` and the operation's number, its steps `~`, its end `<` (`x` failed)
with the time since the start; a child says `(in #N)`. A request's line leaves the
console `operation_columns` for the mark, the number and the time. Parents are passed: a
handler's `web::cause`, the get's `parent`; a reported get gives its connect its own
operation, which `dns::connector` passes to its lookups (its context) and the fetcher's
resolver to its `dns_hook` (`host_events::lookup_parts`), so each of two fetches at once
is its own lookups' parent. With
`web::event_log_levels{}.with(category, level)` each category's level is a run-time byte
too (`log::logger::set_level`; the twin's `environment::set_level`), starting where
`with` puts it; above the option's compile-time minimum, nothing is in the program.
`web::event_log` alone keeps no level table. The twin's recording also keeps the ring's
peak (`environment::log_peak`, `log_dropped`), which its tests hold under half the ring.

### The UEFI host's service sets

`<vtr/web_host/uefi.hpp>` is the UEFI machine and its hook for services beyond a route
table. `uefi_host::run_services<S, Nic>(args...)` brings the machine up (entropy, the NIC
`Nic`, a `net::protocol_stack` with `S::stack_limits` or `default_limits`, its tables a
run of the system pages (no memory for them: a console line and no start), DHCP, the
console), builds `S(nic_machine<Nic>&, args...)` once (a `nic_machine` is a `machine` with
its NIC), and runs `S::run(stop)` beside the receive loop, the DHCP client and the link
watch. The NIC is a template parameter, so an image holds one driver alone (decision
0060): `virtio_nic` (`<vtr/web_host/virtio_nic.hpp>`, x86-64 and AArch64), `e1000e_nic`
and `igb_nic` (`<vtr/web_host/intel_nic.hpp>`, QEMU q35's 82574L and 82576, x86-64). A NIC
type names its `device` and a `start(const nic_wiring&)` that finds, wires and initializes
it (the contract is `uefi.hpp`'s header comment); `vtr_app_uefi`'s `NIC` argument links
the matching driver. `S` may also declare `address_changed()` (after each lease bound or
given up), `link_changed(bool)` (after DHCP is told) and `reports_ready = true` (it prints
its own ready line). `S` binds its own sockets on `machine::stack` (`listen_or_panic`) and
reports from the machine's NIC, DHCP client and pools. The set with options,
`option_services<App, Nic, Options...>` (`uefi_services.hpp`), serves an application
`App`'s handler on port 80 with each option's part beside it (the HTTPS part serves both
ports) and gives the stack's limits at run time (`stack_protocols`, `stack_limits(args...)`:
the connection limit and the options' needs) and prints them at boot (`print_limits`);
`App` is built after the parts from the machine and
the set, and may name the set's frame source (`frames_type`), its server settings and a
task of its own. `web::run<Api>` is that set over `route_app<Api, State...>` on
virtio-net; `examples/web-app/uefi.cpp` is that set over its own `App` (its routes behind
`front`, `/stats`, the counter dump; on virtio-net, the 82574L or the 82576 by macro) with
`mdns` and `test_services` or `https`, including the host's `host_*.hpp` directly (the
`<vtr/web/*.hpp>` headers bring `run`, which names virtio-net).
`vtr_app_uefi(NAME SOURCES [NIC virtio|e1000e|igb] DEPS)` (`cmake/vtr-app.cmake`) builds
an image on this host for a file that calls `run_services` itself.

## Files

- `common/include/vtr/web_host/application.hpp`: `application`, `server_config()`.
- `common/include/vtr/web/host_view.hpp`: `web::host_view`, the hooks a handler reads the
  host through; `view_for`, `no_view`.
- `common/include/vtr/web_host/arena_pages.hpp`: `arena_pages` (the request arenas'
  `alloc::arena_memory`: heap pages on demand, one spare), `default_arena_page_bytes`.
- `common/include/vtr/web_host/limits.hpp`: `default_connection_limit`.
- `common/include/vtr/web_host/limits_report.hpp`: `memory_inputs`, `limits_report`,
  `report_limits` (the memory a native-stack host's limits imply at worst).
- `common/include/vtr/web_host/hosted_symbols.hpp`: `hosted_symbols`, a trace's names and
  classes by the program's appended name table, else by dladdr and the demangler (Linux
  and simulated hosts).
- `common/include/vtr/web/https.hpp`, `h2.hpp`, `h3.hpp`, `mdns.hpp`, `test_services.hpp`,
  `ntp.hpp`, `ipv6.hpp`, `link_local.hpp`: what an application includes to ask for an
  option (the host's `run` and its part for the option).
- `common/include/vtr/web_host/crypto_features.hpp`: `cpu_crypto_features`, the AES
  instructions this CPU has, which `https_server` and `h3_service` give TLS and QUIC.
- `common/include/vtr/web_host/https_h2.hpp`: `web::h2`, `h1_h2` (the HTTP/2 side of
  `https_server`), `h2_alpn`, `h2_streams`.
- `common/include/vtr/web_host/https_h3.hpp`: `web::h3`, `h3_service` (the QUIC endpoint's
  slots and `http3::server` on one UDP socket), `h3_side` (it, the Alt-Svc sets and the
  TCP server under one `when_all`), `h3_alpn`, `h3_storage`.
- `common/include/vtr/web_host/native_h3.hpp`: `bind_native_h3`, the UDP socket of
  `web::h3` on the native stack, with room for the datagrams of many clients at once.
- `common/include/vtr/web_host/h3_handshakes.hpp`: `h3_handshakes`, each HTTP/3
  connection and its handshake as event log operations, read after each turn of the HTTP/3
  server and after its packets went, its requests' ends armed as their FINs go; `h3_told`
  (the logged handler, told each call's connection); `quic_peer`.
- `common/include/vtr/web_host/alt_svc.hpp`: `alt_svc` (the prepared Alt-Svc sets),
  `announced_handler` (a handler with them as its `always_fields`), `h3_announced_handler`
  (one that also names HTTP/3 for HTTP/2's ALTSVC frame), `h2_alt_svc` and
  `serve_announcing_h2` (a host with `web::h2` and no `web::h3`).
- `linux/include/vtr/web_host/host_h3.hpp`, `sim/.../host_h3.hpp`,
  `uefi/.../host_h3.hpp`: each host's HTTP/3 side (`h3_side_of`) and `web::h3`'s part.
- `common/include/vtr/web_host/self_signed.hpp`: `self_signed` (the key, the two
  certificate buffers, `issue`, the fingerprint and pin), `write_pin`,
  `write_fingerprint`; `detail/self_signed.hpp` holds the bodies and `web::tls_identity`'s.
- `common/include/vtr/web_host/ipv6_option.hpp`: `web::ipv6`, `ipv6_view` (the usable
  addresses and DHCPv6's DNS servers).
- `common/include/vtr/web_host/native_ipv6.hpp`: `native_ipv6`, the DHCPv6 client and the
  address watch on a native stack; `no_ipv6_observer`.
- `common/include/vtr/web_host/link_local_option.hpp`: `web::link_local`.
- `common/include/vtr/web_host/native_link_local.hpp`: `native_link_local`, the
  link-local agent on a native stack and when it runs; `link_local_stats`.
- `common/include/vtr/web_host/listed_resolver.hpp`: `listed_resolver`, a resolver asking
  the servers a function lists at each lookup.
- `common/include/vtr/web_host/options.hpp`: `option_needs`, `web::host_option`,
  `web::test_services`, `bulk_sessions`, `needs_of`, `has_option`, `split_options`,
  `event_log_of`.
- `common/include/vtr/web/log.hpp`: what an application includes for `web::event_log`.
- `common/include/vtr/web_host/event_log.hpp`: `host_events` (the messages, levels and
  categories).
- `common/include/vtr/web_host/event_log_option.hpp`: the option, `web::event_log_at`
  (with `console_records` and `valid()`), `web::event_log`, `web::event_log_levels`, and
  `event_config`.
- `common/include/vtr/web_host/boot_steps.hpp`: `boot_steps`, the boot steps recorded once
  each (the first address, the clock's first synchronization).
- `common/include/vtr/web_host/console_queue.hpp`: `console_queue`, the UEFI console's
  queue of the option's records from the page heap.
- `common/include/vtr/web_host/event_text.hpp`: `lookup_text` (a lookup's status) and
  `utc_text`, texts the event log writes.
- `common/include/vtr/web_host/display_out.hpp`: `display_out`, the display's sink in a
  host's fan-out: each record and each change of the lines' UTC offset, with its instant.
- `common/include/vtr/web_host/status_line.hpp`: `format_status`, `ntp_sync`.
- `common/include/vtr/web_host/request_line.hpp`: `fitted_text`, `escaped_columns`,
  `fitted_request` and the console's widths: a request line's method and path shortened to
  fit.
- `common/include/vtr/web_host/delivery.hpp`: `connection_watch`, `held_request`,
  `tls_pump_marks`, `deliveries`: a connection's operation, and request ends
  held until the frames carrying their responses' last bytes are sent (decision 0244 A1);
  over TLS, the last bytes of the records that seal them (the TLS stream's pump hook);
  held after that until the peer acknowledges them ("acked at"). While a connection holds
  an end, one coroutine of its own waits for what the stack does with it
  (`net::tcp_stream::changed`): four looks for each answer, whatever the number of other
  connections.
- `common/include/vtr/web_host/request_log.hpp`: `request_events`, `request_step`,
  `logged_handler`, `served_handler`.
- `common/include/vtr/web_host/reports.hpp`: `no_reports`, `events_reports`,
  `reports_for`, `reports_anything`, `dns_hook`.
- `common/include/vtr/web_host/rtc_seed.hpp`: `rtc_seed`, `seed_clock`, `report_seed`,
  `always_rtc`, `no_rtc_seed`: the NTP clock started at the host's RTC (the UEFI hosts',
  the twin's configured one), giving its time until NTP's.
- `common/include/vtr/web_host/reported_resolver.hpp`: `reported_resolver`, `reported_t`,
  `reporter_t`, `unreported`.
- `common/include/vtr/web_host/lookup_waits.hpp`: `reported_waits`, `reports_waits`: the
  watch that the reported resolvers give a `dns::resolver`, so that each wait for a
  server's answer goes to the lookup's operation (decision 0244 amendment A4).
- `common/include/vtr/web_host/tls_waits.hpp`: `tls_flight_waiting`,
  `tls_record_waiting`: what an HTTPS connection's reads wait on, from `tls_pump_marks`,
  as wait records: the handshake's for the client's flights until its deadline, the
  connection's for the rest of a TLS record and that wait's end (decision 0244 amendment
  A4).
- `common/include/vtr/web_host/tcp_waits.hpp`: `fetch_connect_waiting`, `send_waiting`:
  what a TCP connection's operations wait on, as wait records on the operation live then:
  a fetch's for the SYN-ACK until its retransmission timer (from `web::fetch_hook`), a
  request's whose response the transport holds unsent for the peer's window or for
  acknowledgments (from `connection_watch::waits_on`, at the "sending" step), each with
  its timer's deadline, and that wait's end ("resumed") when the window opens or more is
  sent (decision 0244 amendment A4).
- `common/include/vtr/web_host/h2_waits.hpp`: `h2_window_waiting`: an HTTP/2 response held
  back by the client's stream or connection window, as a wait record on its request's
  operation until the server resets it, and its end when a DATA frame of it goes again
  (from `http2::window_wait` and `window_waited`, through `logged_handler`; decision 0244
  amendment A4).
- `common/include/vtr/web_host/mdns_option.hpp`: `web::mdns`.
- `common/include/vtr/web_host/ntp_option.hpp`: `web::ntp`, `web::ntp_settings`.
- `common/include/vtr/web_host/ntp_service.hpp`: `ntp_service`, the NTP client, pool and
  clock over a host's sockets, timers and resolver; `ntp_events`; `no_stability`,
  `stability_record_for`.
- `common/include/vtr/web_host/clock_stability.hpp`: `clock_stability_record`, the
  service's ADEV, MDEV and TDEV over cadence-gated ensemble offsets, with `web::stability`.
- `common/include/vtr/web/stability.hpp`: `web::stability` (the option),
  `web::clock_stability`, `web::stability_point`, `web::stability_json` (decision 0116).
- `common/include/vtr/web/metrics.hpp`: `web::metrics` (the option), `web::server_metrics`
  and its objects, `web::metrics_json` (decision 0116 amendment A1).
- `common/include/vtr/web_host/metrics_fill.hpp`: `fill_http`, `fill_tls`, `fill_h3`,
  `fill_stack`, `fill_dhcp`, `fill_mdns`, what each host's metrics hook calls.
- `common/include/vtr/web_host/request_counts.hpp`: `request_counter`, the request events
  that count answers by HTTP version and status class for `web::metrics`, and
  `fill_requests`.
- `common/include/vtr/web_host/memory_gauges.hpp`: `pool_gauge`, `pool_registry` (the
  host's buffer pools, listed once with `web::metrics`; `basic_pool_registry` over the
  heap's pages, or a test's page source that refuses) and its `fill_memory`, /metrics'
  memory object (decision 0116 amendment A3).
- `{linux,sim,uefi}/include/vtr/web_host/host_metrics.hpp`: each host's part for
  `web::metrics` (none on Linux; an empty part on the twin and UEFI).
- `common/include/vtr/web/live_log.hpp`: `web::live_log` (the option), `web::log_feed`
  (the ring of formatted lines and the streams' wait), `web::log_stream` (the log events
  route's handler: each line's sequence number its event's id, a reconnecting client's
  Last-Event-ID resumed after) (decision 0116 amendment A2).
- `common/include/vtr/web_host/log_feed_sink.hpp`: `log_feed_sink`, the log sink that
  prints into the feed as the console does (through a `log::text_target`; with
  `web::live_log` the UEFI host's paced console formats through one too, so the image
  holds one console formatter), and `feed_sinks`, how an event-log part adds it only
  with `web::live_log`.
- `{linux,sim,uefi}/include/vtr/web_host/host_live_log.hpp`: each host's part for
  `web::live_log` (none on Linux; an empty part on the twin and UEFI).
- `common/include/vtr/web/zoned_display.hpp`: `web::zoned_display` (the option: canvas's
  `zoned_config`, the lanes, zones and colours), the display drawn as zones of evolving
  operations instead of a text grid (decision 0244).
- `{linux,sim,uefi}/include/vtr/web_host/host_zoned_display.hpp`: each host's part for
  `web::zoned_display` (none on Linux, an empty part on the twin: neither has a display);
  on UEFI, `zoned_screen`, the zoned sink over the firmware's framebuffer with its back
  buffer from the page heap, which the event log's part draws instead of its grid; its
  status bar is the status line less the requests' count (the bar counts the requests
  served beside the operations in flight), and the core's busy share each second; with
  the config's `scan_code`, the corner's code (`canvas::scan_corner`): an http URL of the
  lease's address (version 2), else with `web::ipv6` one of the global or ULA address in
  brackets (version 3, at L: the symbol's bound is 3 only in such an image), else a
  link-local IPv4 address's, else none.
- `common/include/vtr/web_host/busy_meter.hpp`: the busy share: `timed_idle`, the run
  loop's idle source with each wait timed into `host_busy_meter`, which the UEFI host's
  `run_services` uses only for a service set with `measures_busy` (one with
  `web::zoned_display`), and `busy_share`, the percentage of the time since the last
  reading spent outside the waits (unknown, never 0, while no timed loop runs, as under
  Hyper-V's own loop).
- `common/include/vtr/web_host/hook_signal.hpp`: `hook_signal`, a part's wait that a host
  hook ends, with no timer firing.
- `common/include/vtr/web_host/https.hpp`: `web::https`, `web::tls_credentials`,
  `web::tls_identity`, `connect_identity`, `h1_only`, `tls_versions`, `https_server`,
  `connection_budget`, `key_matches_leaf`, `leaf_covers`, `require_leaf_covers`,
  `uptime_clock`; `detail/https_server.hpp` holds the server's bodies.
- `common/include/vtr/web_host/native_mdns.hpp`: `native_mdns`, the responder on a native
  stack, its socket and services.
- `common/include/vtr/web_host/mdns_reports.hpp`: `served_ports`, `detail::describe` and
  `detail::reported_states`, which every host's mDNS part shares.
- `common/include/vtr/web_host/native_test_services.hpp`: `native_test_services`, discard
  and chargen on a native stack.
- `common/include/vtr/web_host/bulk.hpp`: `serve_bulk`, the discard and chargen sessions,
  `bulk_stats`.
- `linux/include/vtr/web/app.hpp`: the Linux host's `run`, `run_with`, `server_for`, its
  fetch parts, pools, `realtime_clock`, `application_for`, `ntp_part_for`,
  `mdns_part_for`, `services_part_for`, and `listen_on`: the HTTP and HTTPS listeners are
  `uring::multishot_listener`s (one accept request each, the connections no accept waits
  for queued up to the connection limit, past it closed and counted); the test services'
  take one accept request per connection.
- `linux/include/vtr/web_host/host_mdns.hpp`: `mdns_part`, the responder on a kernel UDP
  socket with its interface watch, and `mdns_ready_line`.
- `linux/include/vtr/web_host/detail/interface.hpp`: `interface_state`,
  `read_interface`, `default_route_interface`, `move_groups`, `send_with_ttl_255`,
  `open_route_events`.
- `linux/include/vtr/web_host/host_test_services.hpp`: `test_services_part`, discard and
  chargen on io_uring listeners.
- `linux/include/vtr/web_host/host_ntp.hpp`: `ntp_part`, the service on kernel sockets
  with resolv.conf's servers.
- `linux/include/vtr/web_host/host_https.hpp`: the Linux host's HTTPS server
  (`secure_server`, `server_for<true, H2, Reports, V6>`) and its self-signed identity;
  `host_h2.hpp` brings HTTP/2's side; `host_ipv6.hpp` is the IPv6 option (the run's
  listeners serve it); `host_link_local.hpp` the option it accepts and has nothing to do
  for.
- `linux/include/vtr/web_host/linux_tls.hpp`: credentials from files (`--tls-chain`,
  `--tls-key`, `--https-port`), checked at startup, and `https_server_for`.
- `linux/include/vtr/web_host/linux_options.hpp`: `parse_port`, `parse_page_bytes`,
  `parse_timeout_ms`.
- `linux/include/vtr/web_host/host_log.hpp`, `uefi/include/vtr/web_host/host_log.hpp`,
  `sim/include/vtr/web_host/host_log.hpp`: each host's event-log part and its sinks.
- `linux/src/main.cpp`: `main` (`--port`, `--https-port`, `--interface`, `--arena-page`,
  `--dns-timeout-ms`, `--h3-connections`), the descriptor limit (RLIMIT_NOFILE's soft
  limit raised to its hard one: `connections_by_descriptors` says how many connections it
  holds, which is the limit of a program without `web::connection_limit`;
  `reserve_descriptors` refuses a `web::connection_limit` that it cannot hold, exit 2; the
  count, `descriptors_needed` in `linux/include/vtr/web/app.hpp`, includes each served
  listener's multishot accept queue, so the connections it queues besides those served do
  not reach EMFILE either), the signals, getrandom(2), the realtime clock,
  `/etc/resolv.conf`.
- `uefi/include/vtr/web/app.hpp`: the UEFI host's `run`, on `route_nic`.
- `uefi/include/vtr/web_host/route_nic.hpp`: `route_nic`, the NIC `run` serves on:
  virtio-net (an image that finds its NIC at boot has its own file of this name).
- `uefi/include/vtr/web_host/uefi_services.hpp`: `option_services`, `part_context`, the
  primary `option_part`.
- `uefi/include/vtr/web_host/host_https.hpp`, `host_h2.hpp`, `host_mdns.hpp`
  (`ready_line`), `host_test_services.hpp` (`use_segmentation`), `host_ntp.hpp`,
  `host_ipv6.hpp` (`ipv6_console_line`), `host_link_local.hpp`: the UEFI host's parts.
- `uefi/include/vtr/web_host/host_boot.hpp`: `note_nic`, `noted_nic`, `platform_ready_own`,
  `platform_ready`: the boot steps taken before the event log exists, for its boot
  timeline, `platform_ready` on the host's clock (Hyper-V's too).
- `uefi/include/vtr/web_host/uefi_https.hpp`: `image_entropy`, `https_server_for` (the
  image's server, its DRBG and clock), `self_signed_for`, `print_identity` and the HTTPS
  part (its reissue on `address_changed`).
- `uefi/include/vtr/web_host/uefi_routes.hpp`: `route_app`, `lease_resolver` over the
  console's DHCP host, `fetcher_for`, whatever the NIC.
- `common/include/vtr/web_host/lease_resolver.hpp`: `lease_resolver`, a resolver that
  follows a lease's DNS server (no_servers without one), over any host; tested hosted by
  `hello_web_lease_resolver`.
- `uefi/include/vtr/web_host/uefi.hpp`: the NIC contract (`nic_wiring`, `started_nic`),
  the machine and `nic_machine`, `start`, the console's DHCP host, the run loop,
  `run_services` and its hooks, `listen_or_panic`, `print_ready`.
- `uefi/include/vtr/web_host/machine.hpp`: `machine_clock` and `clock_of`, the clock the
  machine runs on, `time_at_boot`, the RTC's, and `time_source`, its name in the event
  log: the platform's (an image that finds them at boot has its own file of this name).
- `uefi/include/vtr/web_host/virtio_nic.hpp`: `virtio_nic`.
- `uefi/include/vtr/web_host/intel_nic.hpp`: `e1000e_nic`, `igb_nic` and their shared
  bring-up.
- `uefi/src/host.cpp`: the machine's bring-up without the NIC, the pools, the fetcher's
  parts, the hooks.
- `uefi/src/virtio_nic.cpp`: virtio-net's bring-up (only the images on that NIC compile
  it).
- `hyperv/include/vtr/web_host/hyperv_adapter.hpp`: `adapter`, NetVSC started, fed to a
  stack and started again whenever the host ends it (the M1 application's Hyper-V image uses
  this directory's headers too).
- `hyperv/include/vtr/web_host/hyperv_boot.hpp`: `bring_up` (the bus, then the adapter),
  `link_watch`, `take_address` (another adapter's address given to the stack and the DHCP
  client), `keep_or_reset` (the adapter kept feeding the stack), and `reset_after` for an
  image that cannot go on (decision 0207).
- `hyperv/include/vtr/web_host/hyperv_pages.hpp`: `shared_pages`, the memory an image shares
  with the host, and `vmbus_line`.
- `hyperv/include/vtr/web_host/hyperv_time.hpp`: `read_time`, the host's time at boot, in
  the RTC's place (decision 0209).
- `hyperv/found/include/vtr/web_host/machine.hpp`, `route_nic.hpp`: in place of the UEFI
  host's files of these names, for an image that finds out at boot whether it is on Hyper-V
  (decision 0208): `hyperv_core`, `on_hyperv`, the clock chosen at boot, and `found_nic` as
  the NIC of `run`.
- `hyperv/found/include/vtr/web_host/found_nic.hpp`: `found_nic`, NetVSC or virtio-net, with
  a run loop for each.
- `hyperv/found/src/found.cpp`: the two choices, made at boot.
- `sim/include/vtr/web/app.hpp`: the simulated host's `run`, `environment`, `bundle` and
  `part_context`.
- `sim/include/vtr/web_host/host_https.hpp`, `host_h2.hpp`, `host_mdns.hpp`,
  `host_test_services.hpp`, `host_ntp.hpp`, `host_ipv6.hpp`, `host_link_local.hpp`: the
  simulated host's parts.

## Ownership, cancellation, allocation

The application's state objects are moved into the host's application object, which lives
as long as the server: the process (linux), the image (uefi, a function-local static) or
the environment (sim, which owns it on the heap and destroys it after the test's stacks).
Each request's arena is an `alloc::arena` (decision 0114) over the host's `arena_pages`
(`arena_pages.hpp`): heap pages of `default_arena_page_bytes` (4 KiB) unless the host is
given another size (Linux: `--arena-page BYTES`; the twin: its environment's
`arena_page_bytes`; the UEFI images keep the default, as they read no start-up options),
taken on demand. A request takes pages as it needs them and gives them back whole when its
response has gone; the memory keeps one page given back as its spare for the next request
and gives the others to the heap at once, so nothing is reserved at start-up and an idle
connection holds no page. An allocation larger than a page is a run from the heap. A
refused page is a run too, and a refused run a refusal. No arena has a ceiling: the
server's limits bound what a request takes (a head over `max_head` is 431, a body over
`max_body` 413), and a refusal of the memory itself is answered 503. A coroutine handler's
frame and what a fetch keeps go in the request's arena too (a handler that binds the
request, in an arena of its own over the same pages, web's `frame_arena`). A fetch's two
buffers come from the fetcher's own pool, not the server's. The UEFI machine keeps every
object the NIC and its transport refer to (the PCI device, the DMA mapper, its memory) for
the image's life.

## Known hazards

- The UEFI host's NICs are virtio-net, the 82574L and the 82576, and on Hyper-V NetVSC;
  `web::run` builds on virtio-net, or on `found_nic` in an image that finds its machine at
  boot (a route-table application cannot name an Intel NIC yet), and the GEM kernel image is
  not on a host.
- The Linux host reads `/etc/resolv.conf` once at start; a change later is not seen.
- The Linux host's mDNS socket shares port 5353 with avahi by `SO_REUSEADDR`: multicast
  reaches both sockets, a unicast datagram only one. The first probe asks for a unicast
  answer (QU, RFC 6762 8.1), so a defence sent to avahi's socket is not seen; the later
  probes and every answer are multicast, so a conflict is still found, a probe later. With
  `web::ipv6` the host's socket is dual-stack, and the kernel gives an IPv4 unicast
  datagram to avahi's IPv4 socket first: a unicast query to the host's IPv4 address
  (RFC 6762 5.5) goes unanswered while avahi runs (over IPv6, and multicast, it is
  answered).
- The Linux host's refusal line for a test-services port takes its reason from `errno`
  as the failed listen left it (uring's failure carries no errno).
- With `web::link_local`, the stack's one ARP probe series is shared: a DHCP client's
  probe of an acknowledged address that starts while the agent probes restarts the
  agent's series (decision 0112 item 7).
- The UEFI images' serial console (COM1's 16550, the PL011 on AArch64) is a UART: at
  115,200 baud a byte takes about 87 µs, so a 100-byte line takes about 9 ms to send. The
  event log's console is paced (`log::paced_console`) behind its own queue
  (`log::queued_sink`): it never holds the core for that, and under a burst it drops its
  own lines (announced on it) while the display and the feed keep every record. But
  `platform::print` (start-up lines, the NIC's and DHCP's console lines, a panic)
  still waits for the transmitter byte by byte, bounded per byte. A print while a log line
  is half out ends that line with a newline and the line's rest is cut (counted, and
  noted before the next log line). The pacing assumes 115,200 baud, the rate COM1 is set
  to; on AArch64 the firmware chose the PL011's.
- On AArch64 under QEMU, a serial reader that stops freezes the guest whatever it does:
  QEMU's PL011 blocks the CPU's thread in its write (hw/char/pl011.c), so the paced
  console's wait is shown on x86-64 alone (`hello_web_serial_stall_qemu`).

## Not supported

- `/stats` and a static address: neither is wired by a host for a route table
  (`web::run`); on UEFI an `App` serves `/stats` itself (`examples/web-app/uefi.cpp`).
- On the Linux host: mDNS on more than one interface, or on an interface found by an
  IPv6 default route alone (an IPv6-only host names it with `--interface`); the
  self-signed leaf naming the interface's addresses (it names the loopback ones and
  `<label>.local`).
- With `web::ipv6`: DHCPv6 address leases (the client takes only DNS servers in the hosts'
  sets), and a stable secret kept across boots.
- With `web::h3`: one TLS server instance for both transports (QUIC's `tls_server_session`
  instantiates `tls::server` over its own provider, a second copy of the handshake code).
  HTTP/3's datagram buffers and request streams in the boot report's worst case (its
  slots are there).
- TLS session tickets, and on Linux a route table's credentials from files (the
  application gives them, or none: self-signed).
- A self-signed certificate naming more than one mDNS label (the one answered for now, not
  the configured one it replaced), or more than `self_signed::max_addresses` addresses
  (with `web::ipv6`, the IPv4 one first, then the usable IPv6 ones).
- A service set that cannot bind its sockets: `listen_or_panic` and the mDNS part panic
  (the stack is fresh and sized from the options, so it is a sizing bug) rather than return
  from `app_main`.
- aarch64-kernel, the Raspberry Pi boards and the constrained profiles: `vtr_app` builds
  nothing there.
- Start-up configuration of a UEFI image (load options): its connection limit and arena
  page size are set when it is built (the `run` call, `default_arena_page_bytes`); on
  Linux the limit has no command-line flag.
- In the event log: the name the TLS client asked for (the hosts' servers accept any
  name and keep none), the Linux host's address, and a log level chosen at run time.

## Verification

- `host_https_reason_test` (`examples/web-app/tests/host_https_reason_test.cpp`, ten
  cases): actual accept/handshake/cleanup transitions for transport EOF and failure,
  deadline and shutdown cancellation, public peer/local alerts and bounded reports; a
  plain connection whose task's frame is refused gets the busy 503, a TLS one is closed,
  each with its budget, slot and response buffer given back (decision 0124).
  `host_https_reason_carrier` checks reason and alert metadata before transport close
  through M1's failure-output carrier. `host_https_reason_throwing_refused` rejects a
  throwing reporter. `host_https_reason_success` checks the actual Linux M1's successful
  clients produce no error reports. Mutations are in
  `examples/web-app/tests/host_https_reason_mutations.json`.
- `host_https_slot_test` (`examples/web-app/tests/host_https_slot_test.cpp`, two cases): a
  TLS connection's slot is wiped, and goes back only when a read that a handler gave up
  has ended.
- `hello_web_twin` (`examples/hello-web`): the sim host on a simulated segment with DNS,
  simulated NTP servers as a rotating pool (DENY, RSTR, unreachable and falseticker
  sources replaced, 503 before the clock is set, step then slews; an RTC's time before
  NTP's, with no Date, and past the holdover) and link faults; under a connection limit
  of 4 (`sim/twin_limits.cpp`) a fourth plain connection answered 503 and the held ones
  served, the limit's arithmetic and the boot report's. `hello_web_qemu` checks the
  image's limits line (the default limit, its worst case the sum of its parts).
- `hello_web_qemu`: the UEFI host in a network namespace with dnsmasq (DHCP, DNS, RAs and
  stateless DHCPv6) and chronyd named pool.ntp.org on both families, the routes, `/now`
  and `/ntp` (the source over IPv6), the holdover, the boot time, vtr.local's A and AAAA
  records over both groups, curl -6 to the SLAAC address; `hello_web_serve_uefi`: the same image through
  `tools/run.py`'s serve mode; `hello_web_serial_stall_qemu`: with the serial port's
  reader stopped, requests are answered as fast as with it running (the paced console).
- The service sets: `examples/web-app`'s UEFI images run on this host, so `m1_uefi`
  (`_shipped`, `_idle`), `m1_uefi_https` (`_shipped`), `interop_uefi` and
  `run_serve_uefi` test `run_services`, its address and link hooks and the ready line a
  set reports itself, on virtio-net; `m1_uefi_e1000e` and `m1_uefi_igb` (`_shipped`)
  the same on each Intel NIC, link flap included.
- The machine found at boot: `platforms/hyperv-x86_64`'s `hello_web_hyperv*_qemu` run
  hello-web's UEFI tests with Hyper-V's parts and on plain KVM, `hello_web_twin_hyperv` its
  twin over NetVSC; `hello_web_footprint_no_hyperv` forbids all of it in `hello_web`.
- The NIC parameter's pay-for-use: `m1_footprint_uefi` forbids the Intel driver, and
  `m1_footprint_uefi_e1000e`, `_igb` (and their `_test`) forbid virtio-net and the other
  chip, and require the host's `uefi_host::` code.
- The Linux host: `hello_web_linux` runs the process in a network namespace with its own
  resolv.conf, dnsmasq and chronyd named pool.ntp.org: `/now` 503 then within 2 s of the
  system's time, `/ntp`, and every response's Date (within a minute of now) on both
  schemes, each over 127.0.0.1 and ::1 (`web::ipv6`'s dual-stack listeners); `run_with`,
  behind both `run`s, asserts at compile time that the router has a Date source.
  Pay-for-use of `web::ntp`: `hello_web_footprint_ntp` requires the service in
  `hello_web`, `hello_minimal_footprint_no_ntp` (tests/hello-minimal) and
  `web_footprint_unused` forbid the clock in a program without it.
- HTTPS (`examples/hello-web`): `hello_web_twin`'s `sim/twin_https.cpp` (one table on
  HTTP, HTTPS/1.1 and HTTPS/2, the self-signed leaf's names and pin, `/cert`, the leaf
  reissued for the SLAAC address and both versions over IPv6, the leaf reissued for
  `vtr-2.local` after another host holds `vtr.local`, which a client resolves and verifies
  by name, a wrong pin and an unknown protocol refused, link faults); `hello_web_linux`
  and `hello_web_qemu` (the printed fingerprint is the served certificate's, it verifies
  for the address, curl pinning the key over HTTP/1.1 and HTTP/2, over IPv6 too on QEMU);
  `hello_web_qemu_mdns_conflict` and `hello_web_mdns_linux_conflict` (the twin's
  `vtr-2.local` case on each host, a Python responder holding `vtr.local` first);
  `hello_web_footprint_https` requires the server side, HTTP/2 and `/cert` in `hello_web`,
  `hello_minimal_footprint_no_tls`, `_no_x509_writer` and `_no_h2` forbid them in a
  program without the options; the web-app's TLS tests run the host's server with
  credentials. HTTP/3: `hello_web_h3_twin` (pages, Alt-Svc on both TCP ports, HTTP/2's
  ALTSVC frame and none when HTTP/3's slots are refused, the awaited and streaming kinds,
  link loss, a connection state the heap refuses closed at once), `hello_web_linux` and
  `hello_web_qemu` (aioquic over HTTP/3 pinning the key, the dashboard and `/metrics`
  included, both Alt-Svc values, the ALTSVC frame read raw (`h2_altsvc.py`: curl 8.5 drops
  it), a client following Alt-Svc from HTTP/2); `hello_web_footprint_h3` requires it,
  `hello_minimal_footprint_no_h3` and `hello_web_footprint_given_credentials` forbid it.
  `hello_web_events_h2_twin`: a host with `web::h2` and no `web::h3` announces `h2` on the
  plain port, nothing on HTTPS.
- Options: `hello_web_twin`'s `sim/twin_mdns.cpp` (vtr.local by query, DNS-SD's
  `_http._tcp` and `_https._tcp`, another name unanswered, a lossy link) and
  `hello_web_qemu` (the ready line, resolved and browsed through the namespace);
  `hello_web_twin`'s IPv6 cases (`sim/twin_ipv6.cpp`: a dual-stack and an IPv6-only
  segment with a router and a DHCPv6 server, SLAAC, AAAA lookups, NTP and HTTP over IPv6,
  vtr.local's AAAA, no DHCPv6 server, link faults); on Linux `hello_web_mdns_linux` (a
  dummy eth0 beside avahi-daemon: the ready lines, A and AAAA, avahi-resolve, GET /, a
  moved address announced in about a second) and `hello_web_services_linux` (discard,
  chargen, the refusal without CAP_NET_BIND_SERVICE, the no-interface notices, a
  connection limit's 503);
  `hello_web_footprint_mdns_ipv6` requires the responder, DHCPv6 and the stack's IPv6 in
  the UEFI `hello_web`, and in the Linux one the responder and `mdns_part` and none of the
  rest; `hello_minimal_footprint_no_mdns`, `_no_ipv6` and `_no_test_services` forbid each
  option's code in a program without it; web-app's UEFI tests run the mDNS, test-services
  and HTTPS parts. `web::link_local`: `hello_web_twin`'s `sim/twin_link_local.cpp` (no
  lease: the wait, the claim, vtr.local and `/` on the address; a lease replacing it and
  its loss bringing one back; an address another host takes replaced); the UEFI part
  builds in `hello_web` but no QEMU test runs without a DHCP server yet. Mutations:
  `examples/hello-web/tests/mutations.json`.
- The event log: `hello_web_twin` (levels, a throw, DNS answers and failures, the NTP
  pool, kisses, step and selection, the status line before and after synchronizing, the
  RTC seed and its failures), `hello_web_events_twin` (an awaited answer and throw, an
  events route streamed through `logged_handler`, the fetcher's lookups, a TLS handshake
  and its failure, "TLS" on HTTP/1.1's lines over it and on no plaintext one),
  `hello_web_linux` (stderr plain on a pipe, coloured on a pty, plain with `NO_COLOR`, the
  NTP lines), `hello_web_events_linux` (the realtime Date without `web::ntp`, the TLS
  line, the HTTPS budget under a limit of 8), `hello_web_qemu` (the console's lines, and
  the screendump equal to them pixel for pixel with the status line read back, on q35's
  VGA and AArch64's ramfb). The report calls' cost without the log: none, by
  `footprint.py diff --symbols` (`examples/hello-web/README.md`).
