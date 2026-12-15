# hello-web

The one-screen REST hello world: `hello.cpp` (40 lines) serves a greeting, items by id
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

### HTTPS

`https/hello_https.cpp` asks for HTTPS the way any application does (decision 0103): it
includes `<vtr/web/https.hpp>` and calls `web::run<api>(web::https{.credentials = ...},
store{})`, so hello.cpp's one table is served on HTTP and on 443 from one router. It
includes hello.cpp unchanged (with its `app_main` renamed) and serves the web-app's
public TEST credentials (a vtr.local leaf; never deploy them). It builds as
`hello_web_https` on every host (the Linux process takes `--https-port N`).

### mDNS

`mdns/hello_mdns.cpp` asks for mDNS the same way (decision 0104): it includes
`<vtr/web/mdns.hpp>` and calls `web::run<api>(store{}, web::mdns("vtr"))`; the host
answers for vtr.local, advertises `_http._tcp` and prints the ready line once the name is
announced. It builds as `hello_web_mdns` on the UEFI and simulated hosts (the Linux host
has no mDNS part).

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
  `fail_plain()` (12 cases, `router_stats::no_room == 0` in each).
- `hello_web_qemu` (`tests/hello_qemu_test.py`, labels netns and qemu): the image in a
  network namespace, dnsmasq leasing the address and answering `pool.ntp.org` with the
  host, where chronyd serves its clock (`tests/ntp_peer.py`); the routes, `/fail`'s and
  `/fail/plain`'s pages (their traces as addresses), each then a request on that
  connection and on a new one; `/now` 503 then the time within 2 s with Date, `/ntp`; with
  chronyd and dnsmasq stopped, `/now` still the time (holdover); it prints the ready time
  since power-on (kvm-x86_64: about 12 s, most of it OVMF and the DHCP address probe).
- `hello_web_serve_uefi`: `tools/run.py hello-web` in serve mode, GET /, Ctrl-C.
- `hello_web_linux` and `hello_web_https_linux` (`tests/hello_linux_test.py`, label
  netns): the Linux process in an unprivileged network namespace with its own mounts
  (resolv.conf naming dnsmasq on 127.0.0.1, chronyd named pool.ntp.org); `/now` 503 then
  the time within 2 s, `/ntp`; the routes, each with a Date field, over HTTP and (the
  second) over HTTPS from the same table; `/fail`'s and `/fail/plain`'s pages with their
  traces by function name (the second: bare 500s), each then `/` again; SIGTERM's exit 0.
- `hello_web_https_twin` (`sim/https_twin_test.cpp`): `hello_web_https` on the simulated
  host; the same routes over HTTP and over HTTPS (the chain verified to the test root for
  vtr.local), the router's and the server's counters shared by both schemes, `/now` over
  HTTPS (503, then the NTP time with Date), a client that asked for another name refused
  before any request, three seeds of link faults (5 cases).
- `hello_web_mdns_twin` (`sim/mdns_twin_test.cpp`): `hello_web_mdns` on the simulated
  host; vtr.local resolved by a legacy unicast query once announced (three probes), then
  GET /; another name unanswered; three seeds of loss and duplication (3 cases).
- `hello_web_mdns_qemu`: the image in the namespace lab; the ready line names vtr.local,
  which resolves to the leased address.
- `hello_web_footprint_no_tls`, `_no_mdns`, `_no_test_services`: `hello_web` holds no
  TLS, X.509, cryptographic or DRBG code and no HTTPS server, no mDNS responder, and no
  discard or chargen; `hello_web_https_footprint`: `hello_web_https` holds the TLS server,
  the DRBG and the host's server, and no TLS client; `hello_web_mdns_footprint`:
  `hello_web_mdns` holds the responder and no TLS or test services;
  `hello_web_footprint_ntp`: `hello_web` holds the NTP client, pool, service and clock
  (`web_footprint_unused` holds a program without `web::ntp` to none of them).
- Mutations: `tests/mutations.json`.
