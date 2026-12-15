# hello-web

The one-screen REST hello world: `hello.cpp` (44 lines) serves a greeting, items by id
(404 for an unknown one), `/now`, the time of day from NTP (`web::ntp("pool.ntp.org")`,
decision 0108: 503 with Retry-After, the seconds to the next poll, until the host's clock
is set), `/ntp`, the NTP service's state (offset, jitter, frequency, stratum, root delay
and dispersion, and per source its reach, offset, delay, jitter and selection state, as
chrony's `tracking` and `sources` show them), and two routes that fail: `/fail` raises a
`vtr::failure`, `/fail/plain` throws an exception of its own whose what() holds markup.
Responses carry Date once the clock is set. `/ntp` is text until the json library lands;
then the page is the `web::time_status` value as JSON.

### The error page

hello.cpp passes `web::error_page{}` to `run` (decision 0105), so a failure is answered with
the standard 500 page: HTML, or plain text when Accept asks for it, with the exception's
type, code and what() (escaped), and the stack trace of its throw: `/fail`'s raise and
`/fail/plain`'s own `throw` alike. `hello_web` is built with `vtr_app(... TRACES)`, which
links throw-trace's capture (the runtime's throw wrapped in the image, interposed on Linux
with libstdc++ kept a shared library, decision 0107 item 7) into every build of it. On
the Linux host and in the twin the trace names functions
(`vtr::raise<vtr::state_conflict>(vtr::errc)`, `fail()`, `fail_plain()`; the Linux
process and the twin export their symbols; built by Clang 20 the raise shows mangled,
since GCC 14's demangler refuses Clang's constrained-parameter mangling; `fail()` and
`fail_plain()` are noinline so that every compiler keeps their frames); in the image it
is addresses. It is opt-in:
`hello_web_https` and `hello_web_mdns` call their own `run` without it, so their 500s are
bare and they link none of the capture, as every application's are by default.
The same file builds, through `vtr_app` (`cmake/vtr-app.cmake`), on each web host
(`platforms/web-host/README.md`):

| Build | Preset | Run it |
|---|---|---|
| `hello_web`, a Linux process on io_uring | linux-gcc, linux-clang | `tools/run.py hello-web --host linux --port 8080` |
| `hello_web.img`, a UEFI image | kvm-x86_64, qemu-aarch64 | `tools/run.py hello-web --host uefi-x86_64 --port 8080` |
| `hello_web_sim`, the twin's library | hosted presets | `tools/check.py test hello_web_twin` |

### The event log

hello.cpp also passes `web::event_log{}` (decision 0108 items 23 to 28;
`platforms/web-host/README.md`, "The event log"): every request with its status and
time, each DNS answer of the NTP pool's lookups, the pool's sources added and replaced,
their kisses and selection, the clock's step, and on the image the clock seeded from the
RTC, the lease and the
carrier, at info and above. On Linux they go to stderr, coloured on a terminal and plain
otherwise (or with `NO_COLOR`); on the image to the serial console in colour, and when the
firmware has a display, to the screen too: the same lines in the same colours under a
status line (the address, uptime, requests served, and "ntp not synchronized" or the
clock's offset after the last adjustment, with the stratum and its age). On the image the
clock starts at the firmware's RTC, so NTP's first adjustment is the RTC's error, not
years; `/now` still waits for NTP. `hello_web` is built with `vtr_app(... EVENT_LOG
DISPLAY)`; `hello_web_https` and `hello_web_mdns` link none of the log, and their report
calls cost nothing: against the program-wide hooks they replaced, `footprint.py diff
--symbols` on kvm-x86_64 shows `hello_web_mdns` 57 bytes and `hello_web_https` 239 bytes
smaller, and with the remaining report call deleted by hand the two images are equal
symbol for symbol.

`tests/events_app.cpp` (`hello_web_events`, Linux and simulated hosts) is a test program,
not a demo: `web::https` and `web::event_log` without `web::ntp`, an awaited route that
fetches, and one that throws after its await, for the host wiring hello.cpp does not
reach.

### HTTPS

`https/hello_https.cpp` asks for HTTPS the way any application does (decisions 0103 and
0108): it includes `<vtr/web/h2.hpp>` and calls `web::run<https_api>(web::https{},
web::h2{}, store{}, web::tls_identity{})`, so hello.cpp's one table, with `/cert` added,
is served on HTTP and on 443 from one router, over HTTP/1.1 and HTTP/2 (ALPN). With no
credentials the host makes a key from its entropy and a self-signed certificate naming
its address at start (reissued for each lease on UEFI), and prints its SHA-256
fingerprint and its key's pin on the console:

```
certificate: self-signed, sha256 fingerprint 3F:A0:...
certificate: key pin sha256//q8Ks...=
```

`/cert` serves both (`sha256 ...` and `pin ...`), and a client pins either:
`curl --http2 -k --pinnedpubkey 'sha256//...' https://ADDRESS/`. It includes hello.cpp
unchanged (with its `app_main` renamed). It builds as `hello_web_https` on every host (the
Linux process takes `--https-port N`).

### mDNS and IPv6

hello.cpp passes `web::mdns("vtr")` and `web::ipv6{}` too (decision 0108 items 29 and 30;
`platforms/web-host/README.md`, "IPv6"): on the image and in the twin the host forms a
SLAAC address from the router's advertisements, takes DNS servers from stateless DHCPv6,
serves HTTP on IPv4 and IPv6 from one dual-stack listener, asks pool.ntp.org's AAAA records
first, answers for vtr.local with its A and AAAA records on both mDNS groups, advertises
`_http._tcp`, and prints the ready line once the name is announced (which no longer waits
for the lease: a link-local address is enough). Each address, DHCPv6's DNS server and the
responder's states are in the event log; the image prints each usable IPv6 address on the
console. The Linux host serves neither and says so on stderr at start.

`mdns/hello_mdns.cpp` asks for mDNS alone (decision 0104): `web::run<api>(store{},
web::mdns("vtr"))`. It builds as `hello_web_mdns` on the UEFI and simulated hosts.

`hello_https.cpp` and `hello_mdns.cpp` pass `web::ntp("pool.ntp.org")` too: hello.cpp's
`/now` takes the NTP clock, which only that option binds.

Under `tools/run.py`'s QEMU serve mode (user networking) the image leases 10.0.2.15 and
its DNS server is slirp's 10.0.2.3, which forwards to the host's: `/now` there uses the
real pool.ntp.org, untried by the tests (they use the netns lab and chronyd).

## Verification

- `hello_web_twin` (`sim/twin_test.cpp`): hello.cpp on the simulated host with a scripted
  DNS server answering pool.ntp.org four addresses at a time, rotated, and simulated NTP
  servers (`sim/ntp_servers.hpp`, ntp's own server): the routes; `/now` 503 with
  Retry-After and no Date until the first step, then the servers' time within a second and
  Date on every response; 503 while the name is NXDOMAIN (the lookups backing off); `/ntp`
  with four distinct sources from a pool of six; DENY and RSTR sources, an unreachable
  one and a falseticker each replaced from the pool; slews after the step; three seeds of
  loss, duplication and reordering; a stop ending the service; `/fail`'s page with its
  trace naming the raise and `fail()`, then the next request served on that connection and
  on a new one; `/fail/plain` escaped in HTML and as is in text, its trace naming
  `fail_plain()`; the event log's lines: each request at its level, a throw as an error,
  the pool's DNS answer and its NXDOMAIN, the pool's sources, kiss, replacement, step and
  selection, the status line before and after the clock is set (its offset after a step
  under a millisecond); the clock seeded from an RTC two seconds slow, one right (a slew,
  no step), one failing and one implausible (23 cases,
  `router_stats::no_room == 0` in each). `sim/twin_ipv6.cpp` (11 cases): a dual-stack and
  an IPv6-only segment, a router advertising the prefix and a DHCPv6 server
  (`sim/ipv6_link.hpp`): the SLAAC address and DHCPv6's DNS server, GET over IPv6 and
  over IPv4 to the one listener, the pool's AAAA records and NTP over IPv6, the log's
  address, DNS server and mDNS state lines, the status line's IPv6 address without IPv4,
  vtr.local's AAAA (and A only with IPv4), an address after the name is served probed
  at once, no DHCPv6 server (no lookup, no spin), three
  seeds of link faults, and the stack limits web::ipv6 adds.
- `hello_web_events_twin` (`sim/events_twin_test.cpp`) and `hello_web_events_linux`
  (`tests/events_linux_test.py`): an awaited answer and an awaited throw each logged
  once, the fetcher's lookup, a TLS handshake and a refused one in the log; on Linux the
  realtime clock's Date on both schemes.
- `hello_web_qemu` (`tests/hello_qemu_test.py`, labels netns and qemu): the image in a
  network namespace, dnsmasq leasing the address, sending RAs, answering stateless DHCPv6
  and `pool.ntp.org` (A and AAAA) with the host, where chronyd serves its clock on both
  families (`tests/ntp_peer.py`); the address found as vtr.local; the routes, `/fail`'s and
  `/fail/plain`'s pages (their traces as addresses), each then a request on that
  connection and on a new one; `/now` the time within 2 s with Date (503 before, when the
  run asks before the clock is set), `/ntp` with the IPv6 source; the SLAAC address from
  the console, GET / with curl -6 to it, vtr.local's AAAA records holding it and its A
  record the lease, asked over IPv4 and IPv6; with chronyd and dnsmasq stopped, `/now`
  still the time (holdover); it prints the ready time since power-on (kvm-x86_64: 7 to
  17 s on a loaded machine, most of it OVMF and the link). On
  a display (q35's VGA at 1280x800, AArch64's ramfb at 800x600) the event log's lines are
  on the console and the QMP screendump equals, pixel for pixel, the grid those coloured
  lines draw (`tools/test-runner/screen_text.py --console`), its status line read back
  from the pixels and matched; `--save-screen PNG` or `$VTR_SAVE_SCREEN_DIR` keeps it, with
  a copy zoomed twice.
- `hello_web_serve_uefi`: `tools/run.py hello-web` in serve mode, GET /, Ctrl-C.
- `hello_web_linux` and `hello_web_https_linux` (`tests/hello_linux_test.py`, label
  netns): the Linux process in an unprivileged network namespace with its own mounts
  (resolv.conf naming dnsmasq on 127.0.0.1, chronyd named pool.ntp.org); `/now` 503 then
  the time within 2 s, `/ntp`; the routes, each with a Date field, over HTTP and (the
  second) over HTTPS from the same table, the second's certificate the printed one, naming
  127.0.0.1, curl pinning its key over HTTP/1.1 and HTTP/2 (`tests/self_signed_check.py`),
  and `/cert`; `/fail`'s and `/fail/plain`'s pages with their traces by function name
  (the second: bare 500s), each then `/` again; SIGTERM's exit 0;
  `hello_web`'s event log on stderr: plain on a pipe (the pool's lookup, the source added
  and the step among the lines, and the notices for mDNS and IPv6),
  coloured on a pty, plain on a pty with `NO_COLOR`.
- `hello_web_https_twin` (`sim/https_twin_test.cpp`): `hello_web_https` on the simulated
  host; the same routes over HTTP, HTTPS/1.1 and HTTPS/2 (the client pinning the key the
  host made), the router's and the server's counters shared by all, `/now` over HTTPS (503,
  then the NTP time with Date) on both versions, the leaf naming the address and `/cert`
  serving its fingerprint and pin, a wrong pin and a client offering only `h3` refused
  before any request, three seeds of link faults (7 cases).
- `hello_web_https_qemu`: `hello_web_https` in the namespace lab; the printed fingerprint
  is the served certificate's, which verifies for the leased address; the routes through
  curl pinning the key over HTTP/1.1 and HTTP/2, `/cert`, then over Python's TLS.
- `hello_web_mdns_twin` (`sim/mdns_twin_test.cpp`): `hello_web_mdns` on the simulated
  host; vtr.local resolved by a legacy unicast query once announced (three probes), then
  GET /; another name unanswered; three seeds of loss and duplication (3 cases).
- `hello_web_mdns_qemu`: the image in the namespace lab; the ready line names vtr.local,
  which resolves to the leased address.
- `hello_web_footprint_no_tls`, `_no_h2`, `_no_test_services`: `hello_web` holds no TLS,
  X.509, cryptographic or DRBG code and no HTTPS server, no HTTP/2, and no discard or
  chargen; `hello_web_footprint_mdns_ipv6`: the image holds the responder, the DHCPv6
  client, the address watch and the stack's IPv6; `_no_mdns` and `_no_ipv6`: the Linux
  process holds none of them; `hello_web_https_footprint`: `hello_web_https` holds the TLS
  server, the DRBG, the host's server, HTTP/2's server and the self-signed issuer, and no
  TLS client, responder or IPv6; `hello_web_mdns_footprint`: `hello_web_mdns` holds the
  responder and no TLS, HTTP/2, test services or IPv6;
  `hello_web_footprint_ntp`: `hello_web` holds the NTP client, pool, service and clock
  (`web_footprint_unused` holds a program without `web::ntp` to none of them);
  `hello_web_footprint_event_log`: `hello_web` holds the logger, its console sink and on
  UEFI the display's sink; `hello_web_https_footprint` and `hello_web_mdns_footprint`
  also forbid the log and the text grid.
- Mutations: `tests/mutations.json`.
