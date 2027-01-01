# hello-web

The walk-through of hello.cpp, its pictures, its image's size and how a request is served
are the [hello-web showcase](../../showcases/hello-web.md); this file is the builds and
the tests.

The one-screen REST hello world: `hello.cpp` (161 lines, 116 of them code: blank lines and
includes aside) serves, over HTTP and over HTTPS with HTTP/1.1 and HTTP/2, a greeting, or
for a browser (a client that prefers `text/html`) the dashboard, `dashboard.html` and its
clock and chart script `/dashboard.js` embedded in the build (decision 0116: the clock,
the NTP sources and the clock's stability as charts, refreshed every 5 s from the JSON
routes), items by id as JSON (404 for an unknown one), `GET /items` with all of them as a
JSON array, `POST /items` reading an item as JSON into one of eight fixed slots
(`web-json`, decision 0110: 201 with the item and its id, 415 for another media type, 400
with an RFC 9457 problem naming the bad member, 413 past the server's body limit, 507 when
the slots are full), `/now`, the time of day as JSON with where it comes from
(`web::ntp("pool.ntp.org", {.local = "time.home.arpa"})`, decision 0108 amendment A4;
`vtr/web/time_json.hpp`): `"quality":"synchronized"` with the stratum, the last
adjustment's offset and the seconds since it, or `"past_holdover"` with the same; before
NTP's first adjustment the RTC's time, `"quality":"rtc"` and nothing more, on a host with
one; 503 with Retry-After, the seconds to the next poll, while there is no time at all),
`/ntp`, the NTP service's state (offset, jitter, frequency, stratum, root delay and
dispersion, and per source its reach, poll, offset, delay, jitter, kisses and selection
state, as chrony's `tracking` and `sources` show them): text, or the same
`web::time_status` as JSON when the client prefers `application/json` (two routes
negotiated by Accept, each answer with `Vary: Accept`), `/stability`, the clock's ADEV,
MDEV and TDEV at eight averaging times as JSON (`web::stability{}`: the NTP service
retains one actual slew's offset per nominal poll interval as a phase sample, with a 1%
monotonic arrival-time tolerance; early burst or near-concurrent source updates are
ignored and missed intervals restart the series, `libraries/time/stability/`), `/metrics`,
the host's counters as JSON (`web::metrics{}`, decision 0116 amendment A1: uptime, the
HTTP server's and the router's, the answers by HTTP version and status class, TLS
handshakes, on the native stack its IP and TCP counters, the DHCP client's on UEFI and the
mDNS responder's; amendment A3: the memory gauges, the page heap's pages, the default
pool's chunks, each of the host's buffer pools with its buffers held and leased and the
request arenas' pages; amendment A5: the requests the server refused itself, per version,
and the connections refused before a version was known), which the dashboard's server
panel shows through `/metrics.js` (`metrics.js`, embedded as the page is), `/log`, the
live log as server-sent events (`web::live_log{.records = 128}`, amendments A2 and A4:
twice the default ring, so a reader that comes after the lease still gets the boot's
lines, whatever the waits wrote before it; each console line as an event named for its
level, an error line's "err", "dropped" with the count a stalled reader missed), which the
log panel shows through `/log.js` (`log.js`, embedded the same way; a text log, it leaves
out the asides the console leaves out, a request's "acked at" and the boot's steps) and
the operations panel through `/waterfall.js` and `/zones.js` (`waterfall.js`: the
display's lanes, a bar per operation, drawn from the same lines; `zones.js`: its zones, a
row per operation, the chain of the row pointed at or clicked, a live row's wait after its
state with the time left, "probe 1 of 3 · timer, 180 ms left", as the display shows it
(decision 0244 amendment A4; the text log leaves waits out), and "you" on the page's own
requests, which carry its `?you=` tag; no path shown, on the page or the display, holds a
tag), `/cert`, the fingerprint and key pin of the certificate the host made, and two
routes that fail: `/fail`, a coroutine, awaits a task (`ship`) whose call to `take` raises
a `vtr::failure`, which `fail` wraps in its own `order_failed` (`std::throw_with_nested`),
`/fail/plain` throws an exception of its own whose what() holds markup. Responses carry
Date once NTP set the clock (not from the RTC's time: nothing checked it).

### The error page

hello.cpp passes `web::error_page{}` to `run` (decision 0105), so a failure is answered
with the standard 500 page: HTML, or plain text when Accept asks for it, with the
exception's type, code and what() (escaped), and the calls that led to its throw:
`/fail`'s raise and `/fail/plain`'s own `throw` alike. `/fail`'s page says that
`order_failed` was thrown while `fail` handled a `vtr::state_conflict`, the root cause
(decision 0107 item 8), then lists the calls that led to the first thrown: `take`, `ship`,
the coroutines that awaited it (`fail`, the router's and the connection's, down to the
detached task that runs the connection: items 2 and 3), and what ran them; then those of
`order_failed` as far as they differ. The application's calls (`take`, `ship`, `fail`,
`app_main`: functions hello.cpp declares, by the build's debug information, item 10a) are
shaded, each with its place in hello.cpp and that line of the source; the platform's are
folded. At the page's end all of it is text, with the addresses that
`tools/symbolize/symbolize.py` reads from a saved or copied page. The Linux host and the
twin show the same. `web::error_page{.source_lines = false}` leaves the source lines out,
`{.shown = false}` answers the bare 500, and `web::error_page_without_source{}` keeps the
source out of the program altogether; a server that strangers can reach should not show
the page ([web's guide](../../libraries/net/web/USAGE.md#when-it-goes-wrong)). `hello_web`
is built with `vtr_app(... TRACES)`, which links throw-trace's capture (the runtime's
throw wrapped in the image, interposed on Linux with libstdc++ kept a shared library,
decision 0107 item 7) into every build of it. The trace and the awaited frames are named
from the same name table everywhere (`take(...)`, `ship(...)`,
`vtr::web::router<...>::pull_body<...>(...)`): in the image it is embedded; the Linux
process and the twin's test binary get it appended to their file after the link
(`vtr_trace_names`), and name what it does not hold (the shared libraries' frames) by
their exported symbols. `strip` drops the appended table; a stripped Linux process names
only its exported functions, shows a coroutine's frames as addresses and marks no class.
`take` is noinline so that every compiler keeps its frame, a function that the compiler
inlines being named all the same (`hello_inlined_linux`, `hello_inlined_qemu`). It is
opt-in: an application that does not pass it answers a bare 500 and links none of the
capture (`hello_minimal_footprint_no_trace`, tests/hello-minimal).

The pages as the image serves them are in the
[showcase](../../showcases/hello-web.md#reading-it-top-to-bottom)
([docs/README.md](docs/README.md) has their build).

The same file builds, through `vtr_app` (`cmake/vtr-app.cmake`), on each web host
(`platforms/web-host/README.md`):

| Build | Preset | Run it |
|---|---|---|
| `hello_web`, a Linux process on io_uring | linux-gcc, linux-clang | `tools/run.py hello-web --host linux --port 8080` |
| `hello_web.img`, a UEFI image | kvm-x86_64, qemu-aarch64 | `tools/run.py hello-web --host uefi-x86_64 --port 8080` |
| `hello_web_hyperv.img`, a UEFI image for Hyper-V and KVM that finds out at boot which it is on (`platforms/hyperv-x86_64/README.md`, decision 0208) | kvm-x86_64 | `tools/check.py test -p kvm-x86_64 hello_web_hyperv_qemu` |
| `hello_web_sim`, the twin's library | hosted presets | `tools/check.py test hello_web_twin` |

### The event log

hello.cpp also passes
`web::event_log_levels{}.with(vtr::log::cat::ntp, vtr::log::level::debug)` (decision 0108
items 23 to 28, decision 0244; `platforms/web-host/README.md`, "The event log"): the event
log with a level per category that can change while it runs, NTP's debug lines (each slew)
on from the start. What takes time is an operation, a line when it starts (`>`), its steps
(`~`) and its end (`<`, or `x` when it failed), tied by its number and with the time it
took: every request with its status, each DNS answer of the NTP pool's lookups, the pool's
sources added and replaced, their kisses and selection, the clock's step, and on the image
the time from the RTC and the move from it to NTP's (by how much), the lease and the
carrier, at info and above (NTP's from debug). On Linux they go to stderr, coloured on a
terminal and plain otherwise (or with `NO_COLOR`); on the image to the serial console in
colour, and when the firmware has a display, to the screen too, as zones
(`web::zoned_display`, canvas's zoned sink): a waterfall of the last four seconds with
four lanes that grow while their operations overlap, HTTP, TLS, NET and OTHER (DNS, mDNS,
DHCP, NTP and the boot, each bar in its own category's colour), and the zones Web, then
Network and Time side by side, where each operation is a line with an activity ring while
it runs and a check or a cross when it ends, its start time (in Web), label, state and
ticking duration, a live line pinned at its zone's foot until it ends, a connection's
state its version and requests so far; the first screen's Web zone is the boot's timeline
(BOOT rows: the platform ready with its memory, the NIC up, the listeners, the address,
the clock synchronized, each at the instant it happened), which the first requests push
out; in the colours of one theme (`colors.cpp`, checked when it compiles for contrast and
colour blindness), whose style sheet the dashboard takes from `/theme.css`, so the screen
and the browser match. Above them a status bar (the address, the time, requests served,
and "ntp not synchronized" or the clock's offset after the last adjustment, with the
stratum, its age and the server it was made from, or "past holdover"; then a
kiss-o'-death, while not synchronized or for ten minutes after it came, as the display's
columns allow). On the image the clock starts at the firmware's RTC and gives its time at
once: `/now` answers it with `"quality":"rtc"`, and every line is stamped with it marked
`~HH:MM:SS.cc`, then with NTP's `HH:MM:SS.mmm` from NTP's first adjustment, which is the
RTC's error, not years (the uptime `+S.mmm` only on a host with neither). With
`web::https` each TLS handshake is a line too (its ALPN), and a request over HTTP/1.1 on
that port says `HTTP/1.1 TLS`. `hello_web` is built with `vtr_app(... EVENT_LOG DISPLAY)`;
an application that does not pass `web::event_log` links none of the log, and its parts'
report calls cost nothing (`hello_minimal_footprint_no_log` and `_no_display`).

The display's animation is at the top of the [showcase](../../showcases/hello-web.md).
Retake the pictures with `tools/screenshots/screenshots.py`;
[docs/README.md](docs/README.md) captions each and names the build.

`tests/events_app.cpp` (`hello_web_events`, Linux, simulated and UEFI hosts) is a test
program, not a demo: `web::https` and `web::event_log` without `web::ntp`, an awaited
route that fetches, and one that throws after its await, for the host wiring hello.cpp
does not reach. Its variant macro `HELLO_EVENTS_IPV6`, set by
`examples/hello-web/CMakeLists.txt` on `hello_web_events6` (every host), adds `web::ipv6`,
and its fetching routes take `web::fetcher6`, so each host's IPv6 fetch path is built and
the Linux and simulated ones run; `HELLO_EVENTS_H2`, set on `hello_web_events_h2` (every
host), adds `web::h2` without `web::h3`, so a host's HTTP/2-only Alt-Svc is built and
tested; `HELLO_EVENTS_H3`, set on `hello_web_events_h3` (simulated host), adds `web::h3`
without `web::ipv6`, so HTTP/3 on an IPv4-only socket is tested; `HELLO_EVENTS_UNCOVERED`,
set on `hello_web_events_uncovered` (Linux), adds
`web::mdns("uncovered")`, a name the given leaf does not cover, so the Linux host's panic
at start is tested.

### HTTPS

hello.cpp asks for HTTPS the way any application does (decisions 0103 and 0108): it
includes `<vtr/web/https.hpp>` and `<vtr/web/h2.hpp>` and passes `web::https{}`,
`web::h2{}` and the state `web::tls_identity{}` to `run`, so its one table is served on
HTTP and on 443 from one router, over HTTP/1.1 and HTTP/2 (ALPN). Its HTTP/2 requests have
a whole-request deadline, the host's HTTP/1.1 head and body timeouts together
(`http2::server_config::request_timeout`, which the host sets from them): the showcase
serves anyone on its network, and without it a client that keeps one POST open with a
frame before each read timeout would hold a request buffer for as long as it likes, which
an HTTP/1.1 client cannot. A response waiting for window has a deadline too, the host's
HTTP/1.1 write timeout (`window_timeout`): a client that never reopens a stream's window
has it reset rather than holding the response's buffers. With no credentials the
host makes a key from its entropy and a self-signed certificate at start naming
`vtr.local` (`web::mdns`), its IPv4 address and, with `web::ipv6`, its usable IPv6
addresses, reissued on the same key for each lease and each change of the IPv6 addresses
on UEFI and in the twin, and prints its SHA-256 fingerprint and its key's pin on the
console:

```
certificate: self-signed, sha256 fingerprint 3F:A0:...
certificate: key pin sha256//q8Ks...=
```

`/cert` (the host's `web::tls_identity_page`) serves both (`sha256 ...` and `pin ...`),
and a client pins either: `curl --http2 -k --pinnedpubkey 'sha256//...' https://ADDRESS/`.
The Linux process takes `--https-port N`.

### mDNS and IPv6

hello.cpp passes `web::mdns("vtr")` and `web::ipv6{}` too (decision 0108 items 29 and 30;
`platforms/web-host/README.md`, "IPv6"): on the image and in the twin the host forms a
SLAAC address from the router's advertisements, takes DNS servers from stateless DHCPv6,
serves HTTP and HTTPS on IPv4 and IPv6 from one dual-stack listener per port, asks
pool.ntp.org's AAAA records first, answers for vtr.local with its A and AAAA records on
both mDNS groups, advertises `_http._tcp` on 80 and `_https._tcp` on 443, and prints the
ready line once the name is announced (which no longer waits for the lease: a link-local
address is enough), and a fresh one when a conflict renames it (`ready: vtr-2.local ...`).
Each address, DHCPv6's DNS server and the responder's states are in
the event log; the image prints each usable IPv6 address on the console. The Linux host
serves IPv6 on dual-stack listeners (its OS owns the addresses, and `hello_web_linux`
reaches each port over ::1), and asks NTP's pool over IPv6 through resolv.conf's servers
of both families (decision 0108 item 33; `hello_web_linux_routed6` over a routed address).
It answers for vtr.local too, on the interface of its default route (or `--interface IF`),
beside avahi on port 5353, reading the addresses again whenever rtnetlink says they
changed (decision 0108 item 30), and prints `serving on http://vtr.local:8080/` once the
name is served (`hello_web_mdns_linux`), and the lines by vtr-2.local after a rename.

### Link-local addresses

hello.cpp passes `web::link_local{}` (decision 0112; `platforms/web-host/README.md`, "IPv4
link-local addresses"), and its build `LINK_LOCAL`: on the image and in the twin, when no
DHCP lease has come ten seconds after the start (or after a lease is lost), the host
claims a 169.254/16 address with ARP probes, serves on it and answers vtr.local with it,
so two machines on one cable with no DHCP server still find each other; DHCP keeps trying,
and a lease replaces the address. The image prints `link-local address A` on the console.
On Linux the option does nothing: the OS owns the addresses.

tests/hello-minimal (`hello_minimal`, decision 0108 item 31) is hello.cpp's `/` and
`/items/{id}` with no option: its `hello_minimal_footprint_no_<part>` gates prove that an
application asking for none of these parts links none of their code.

No pool is static (decision 0113): the host's buffer pools, TCP's and the services' are
paged pools that take slabs from the page heap as they are used, and each TLS connection
takes its memory when it is admitted. `.bss`, measured with `tools/footprint/footprint.py
diff --symbols` on 2026-12-17, before and after the static pools became paged:

| Image | kvm-x86_64 | qemu-aarch64 |
|---|---|---|
| `hello_web` | 3,768,357 to 548,901 bytes | 3,850,400 to 626,848 bytes |
| `hello_minimal` | 2,699,329 to 516,161 bytes | 2,781,361 to 594,097 bytes |

What `.bss` still holds is the boot CPU's stacks and page tables, the exception states
and the NIC driver's object.

What the pools hold once used is measured, not computed: `/metrics`' memory object
(decision 0116 amendment A3) gives the system page heap's gauge and each pool's buffers,
and `hello_web_qemu` prints them after its requests and 3 s idle; on kvm-x86_64,
2026-12-22 (the `/metrics` request's own connection holds a `conn`, `resp`, `tcp rx` and
`tcp tx` buffer):

| Pool | Stride | Held | Leased |
|---|---|---|---|
| page heap (all chunks) | 4,096 | 512 pages taken (2,048 KiB): 309 held, 202 free | |
| `rx` (the NIC's receive buffers, posted) | 2,048 | 260 buffers, 532,480 bytes | 257 |
| `tcp rx` | 131,072 | 1 buffer, 131,072 bytes | 1 |
| `tcp tx` | 16,384 | 1 buffer, 16,384 bytes | 1 |
| `conn` | 16,384 | 1 buffer, 16,384 bytes | 1 |
| `resp` | 4,096 | 4 buffers, 16,384 bytes | 1 |
| `dhcp`, `tx`, `h3 datagrams`, `ntp dns`, `dhcp6`, `mdns` | 2,048 | 4 buffers, 8,192 bytes each | `mdns` and `h3 datagrams` (QUIC's receive) 1, the rest 0 |
| `ntp` | 128 | 32 buffers, 4,096 bytes | 1 |
| `reasm` | 9,216 | none | 0 |

The default pool held 1 chunk (none given back); the request arenas 1 page, no spare,
peak 64,144 bytes held. On qemu-aarch64 (2026-12-17, from the console report `/metrics`
replaced) each pool held the same, the page heap 1,176 KiB of its 2,048.

A pool's slab is the smallest power-of-two run of pages holding four buffers, so a small
pool that has been used keeps a page or two (decision 0113 item 7). A slab's 112-byte
record comes from the allocators' default pool and is not in the table; the page heap's
held pages also count the request arenas, coroutine frames and the stack's tables.

Under `tools/run.py`'s QEMU serve mode (user networking) the image leases 10.0.2.15 and
its DNS server is slirp's 10.0.2.3, which forwards to the host's: `/now` there uses the
real pool.ntp.org and time.home.arpa, untried by the tests (they use the netns lab and
chronyd); `tools/screenshots/screenshots.py --live-net` takes the pictures that way. The
additional hostname reserves one of four associations; the other three are distinct pool
addresses. If the local name fails, all slots remain available to the pool. Both names use
the configured DNS resolver; LAN deployments must make time.home.arpa (RFC 8375's name for
a home network, a unicast DNS name) available there. The NTP engine filters each source,
rejects falsetickers by interval intersection, clusters the survivors, and combines their
offsets weighted by root distance. The dashboard shows which sources contribute and each
source's measured offset, round-trip delay, jitter, dispersion, polling interval, accepted
replies, sent packets and KoD count. Missing measurements remain absent rather than
appearing as zero. The clock's stability charts use discipline updates, not synthetic
interpolated samples. The event log shows every resolved address and successfully sent NTP
query. The initial validated time adjustment is followed by `ensemble acquired` when an
actual slew uses at least two contributing sources, then `ensemble refined` on a further
multi-source slew at least one nominal poll later. These lines include the contributor
count, measured offset and frequency correction; subsequent discipline continues at every
usable update, with routine slews logged at debug level. If local discovery fails while
the pool fills every association, the local name is retried on the next pool lookup after
a source needs replacing; it is not polled in the background while the pool is full.

Retake README and showcase media with `python3 tools/screenshots/screenshots.py
--live-net`: one boot on QEMU's user-mode network, NAT through the host's own connection
(no root, no change to the host), with the HTTP traffic driven through loopback forwards.
The guest gets QEMU's DHCP lease and DNS forwarder, which asks the host's resolver, so it
resolves pool.ntp.org and time.home.arpa itself to their real addresses and queries the
real servers, with no lab, relay or added delay; the ordinary poll schedule bounds the
pool traffic. It refuses before booting unless the host resolves both names, and after
the traffic unless time.home.arpa and two pool sources had replies accepted. The
user-mode network carries no multicast, so mDNS has nobody to answer (the log shows it
advertising), and no IPv6 from the LAN: the guest's second IPv6 address is from QEMU's
own site-local prefix, fec0::/64. Ordinary development captures and tests omit the live
flags and use only local chronyd fixtures.

`--live-ntp` instead relays NTP packets unchanged from three host-resolved pool addresses
and time.home.arpa into the private QEMU lab (16 requests per peer at most), DHCP and mDNS
staying in the lab. For a machine already configured by its administrator with an
accessible TAP bridged onto the LAN, `--lan-tap IFACE` captures one boot with real LAN
DHCP, DNS, mDNS and NTP; it does not configure the host's network or create a bridge
(Wi-Fi cannot bridge a guest's MAC, so it normally needs a wired link).

## Verification

`tools/tests/test_events_linux_admission.py` controls delayed connection reclamation
with an owned HTTP/1.1 peer. The old immediate fetch is refused; the events harness
waits only on empty admission 503s, then retains the admitted greeting transport for
one independently checked fetch. A closing greeting, unexpected response and permanent
refusal fail; the latter uses a deterministic clock. Socket identity and disabled
automatic reconnect prevent the probe itself from recreating the cleanup race.
The retained socket receives the fetch's independent 10-second I/O timeout; a
near-deadline admission fixture delays its fetch response beyond admission's remainder.
`tools/tests/events_linux_admission_mutations.json` proves these guards.

`tools/tests/test_hello_qemu_keepalive.py` exercises the error-page oracle over owned
loopback TCP: retained sockets and separate new connections pass, while closure after
either response fails. It also checks bare bodies, page fragments, named frames and
new-connection liveness. `tools/tests/hello_qemu_keepalive_mutations.json` restores the
old reconnecting oracle and removes the following response's socket guard.

`tools/tests/test_hello_qemu_limits.py` exercises the QEMU harness's real caller with
the three registered DNS scenarios and the saved limits output. `--image-https`
declares the image's selected TLS profile independently of `--https`, which requests
HTTPS probes. Presence and absence of TLS, both probe selections, resource arithmetic,
connection counts and RAM bounds are checked offline; regression mutations are in
`tools/tests/hello_qemu_limits_mutations.json`.

- `hello_web_h3_twin` (`sim/twin_h3.cpp`, 19 cases; its client in `sim/h3_client.hpp`):
  hello.cpp over HTTP/3 on the
  simulated UDP with `http3::testing::client` pinning the key: the greeting, an item, a
  404 and `/metrics`, no Alt-Svc over HTTP/3, the service's counts and the host's 2048
  octets advertised as its receive limit (its datagram buffers); `/metrics`' `http3` row
  (a 200, a 404 and a 431 the connection answered itself) and `h3` object; Alt-Svc on port
  80 (every TLS alternative) and on TCP 443 (h3 alone); two pipelined requests on port 80
  counted on their connection, the first ended when sent; a QUIC handshake logged as an
  operation to its confirmation, and one the client refuses to its alert; the QUIC
  connection an operation, the parent of its handshake and requests, each request ending
  when its response's FIN went (with a 2 KiB client window `/waterfall.js` a round trip
  after `/`), and closed after 2 requests; a later connection in the same slot counting
  its own requests; a `/log` stream
  over HTTP/2 on TCP 443 logged from the client's address; an HTTP/2 connection on TCP 443
  read frame by frame (`sim/h2_frames.hpp`), one ALTSVC frame on stream 0 naming h3 for
  its first request's origin before the response's HEADERS; an HTTP/2 response on TCP 443
  that its client's 8-byte stream window holds back telling "stream's window, 30.0 s
  left" once, through the Alt-Svc handler and `/metrics`' counter, and "resumed" once
  when the client reopens the window; with a router's
  advertisement,
  HTTP/3 at the SLAAC address and then at the IPv4 one on the same dual-stack socket, and
  Alt-Svc on IPv6 TCP connections to both ports, then HTTP/3 there; a POST past the QUIC
  stream's window pulled as it arrives (201), one past `max_body` 413; a POST answered 201
  and read back, `/fail` a 500 counted as a handler failure, `/log` streaming until the
  client goes silently, then ended by the server's idle timeout and logged from the
  client's address; three seeds of link loss, jitter and duplication; a connection whose
  state the heap refuses closed at once (`refused_connections`), the next one served;
  HTTP/3's slots refused at start, so neither TCP port announces it, HTTP/2 sends no
  ALTSVC frame, and no QUIC connection is served. Mutations in `tests/mutations.json`.
- `hello_web_dashboard_waits` (`tests/dashboard_waits_test.py`, 11 cases; skipped
  without Node): log.js, zones.js and waterfall.js in Node, given /log's lines. A wait
  after the row's state, or alone when both do not fit. The time left counting down,
  under 10 ms in tenths, none under a millisecond or past the deadline. "resumed", the
  next progress and "due" each handled. The text log leaving the wait out.
- `hello_web_twin` (`sim/twin_ntp4.cpp`, 1 case): an IPv4-only NTP composition waits
  for its lease without polling, synchronizes through its DNS server, and follows
  lease loss and a replacement DNS server. The mutation spec is
  `tests/mutations.json`.
- `hello_web_twin` (`sim/twin_test.cpp`): hello.cpp on the simulated host with a scripted
  DNS server answering pool.ntp.org four addresses at a time, rotated, and simulated NTP
  servers (`sim/ntp_servers.hpp`, ntp's own server): the routes; `/` the dashboard for a
  client that prefers HTML, byte for byte, the greeting for one that asks for text, any
  type or none, 406 for neither; the stability record's ADEV, MDEV and TDEV against a
  series' exact values, a step, a poll change and a bad offset; `/stability` empty before
  the first slew, then with its deviations; `/metrics` (`sim/twin_metrics.cpp`, the
  fixture in `sim/twin.hpp`, the clients' read in `sim/read_all.hpp`) with the server's,
  the router's, the TLS part's, the stack's and the mDNS responder's counters, the answers
  by version and status class (a throw as 5xx; HTTP/1.1 and HTTP/2 rows in
  `sim/twin_https.cpp`) with the server's own refusals by version (a parse refusal in
  HTTP/1.1's `bad_requests`; an HTTP/2 field list over the limit and a malformed HTTP/2
  request in HTTP/2's, sent by a client that writes frames itself, `sim/h2_frames.hpp`;
  the fill from both servers' counters), the DHCP fill, the display fill (the paint task's
  frames, longest and mean frame, no mean before a frame), its uptime against the
  simulated clock, the memory gauges (each pool listed in order with its size and strides,
  the page heap where the build has one, the arenas; a load of five held connections seen
  as five more conn buffers leased, and none once they end) and the pool registry past its
  first page and with its page source refusing (the pools left out in `pools_unlisted`,
  those listed kept), `/metrics.js`, `/log.js`, `/zones.js` and `/waterfall.js` as
  JavaScript (the page loading the operations' after the log's), and a view with no hooks
  answering 404; `/now` 503 with Retry-After and no Date until the first step, then the
  servers' time within a second as JSON (its quality, stratum, offset and age) and Date on
  every response; 503 while the name is NXDOMAIN (the lookups backing off); each NTP
  lookup's wait for the server's answer, and on a link losing 20 % each round's wait once
  with its own deadline (2.0 s, then 4.0 s), the lookup ending after; `/ntp` with
  four distinct sources from a pool of six, as text for no Accept, curl's and a browser's,
  as JSON when preferred (its members and units checked against the status), 406 for
  neither, each with `Vary: Accept`; DENY and RSTR sources, an unreachable one and a
  falseticker each replaced from the pool; a server that sends RATE to the client's
  initial burst kept, polled a step slower and refusing nothing more for an hour, the kiss
  logged once and counted on `/ntp` (its row's own poll and kiss in the text); with one
  server and no RTC, the Linux host's case, right after the step of years `/now`'s offset
  is what the step left and `/ntp`'s JSON says synchronized; slews after the step; three
  seeds of loss, duplication and reordering; a stop ending the service; `/fail`'s page
  with its trace naming the raise and `take`, no frame marked, and at least three awaited
  coroutines after it, then the next request served on that connection and on a new one;
  `/fail/plain` escaped in HTML and as is in text, its trace naming `fail_plain()`; the
  event log's lines: each request at its level, a throw as an error, the pool's DNS answer
  and its NXDOMAIN, the pool's sources, kiss, replacement, step and selection, the status
  line before and after the clock is set (its offset after a step under a millisecond, the
  server it was made from), a lone source's DENY kiss on it, a RATE kiss on it for
  `status_kiss_shown`, and a server or kiss its columns cannot hold left out; an RTC two
  seconds slow (its time on `/now` and the status line, no Date, then NTP's and the move
  from it), one right (a slew, no step), one failing and one implausible (no time until
  NTP's), and past the holdover (40 cases, `router_stats::no_room == 0` in each).
  `sim/twin_ipv6.cpp` (12 cases): a dual-stack and an IPv6-only segment, a router
  advertising the prefix and a DHCPv6 server (`sim/ipv6_link.hpp`): the SLAAC address and
  DHCPv6's DNS server, GET over IPv6 and over IPv4 to the one listener, the pool's AAAA
  records and NTP over IPv6, the log's address, DNS server and mDNS state lines, the
  status line's IPv6 address without IPv4, vtr.local's AAAA (and A only with IPv4), an
  address after the name is served probed at once, no DHCPv6 server (no lookup, no spin),
  three seeds of link faults, and the stack limits web::ipv6 adds. `sim/twin_https.cpp`
  (16 cases): the same routes over HTTP, HTTPS/1.1 and HTTPS/2 (the client pinning the key
  the host made), a 60,000-octet POST streaming beside two GETs on one HTTP/2 connection
  (the GETs completing first), the router's and the server's counters shared by all,
  `/now` over HTTPS on both versions, the leaf naming the address and vtr.local and
  `/cert` serving its fingerprint and pin, no dNSName without a label, IPv6 SANs, the leaf
  reissued on the same key for the SLAAC address and both versions answering over IPv6, a
  renamed identity naming its new label from the next issue, another host holding
  vtr.local so the leaf is reissued for vtr-2.local, which a client resolves by mDNS and
  verifies by name, a wrong pin and a client offering only `h3` refused before any
  request, three seeds of link faults, and `web::https{}` and
  `web::https{.credentials = ...}` deducing different types. `sim/twin_mdns.cpp` (5
  cases): vtr.local by a legacy unicast query once announced, then GET /; DNS-SD naming
  `_http._tcp` on 80 and `_https._tcp` on 443; another name unanswered; three seeds of
  loss and duplication. `sim/twin_link_local.cpp` (5 cases): no DHCP, so after the wait a
  169.254/16 address with prefix 0, vtr.local and GET / on it from a link-local client; a
  lease replacing it (vtr.local re-announced with the lease) and its loss bringing one
  back after the wait; the event log's line for each change (bound, given up for a lease,
  bound again; a warning for one lost to a conflict); an address another host takes
  replaced; a lease before the wait ends, no claim. `sim/twin_json.cpp` (9 cases): an item
  as JSON, one posted (escapes and a surrogate pair) answered 201 and read back, its
  request's quiet "reading body" status; `/items` listed by GET before and after a POST
  and with every slot full, 405 with `Allow` for DELETE; 415 for no, another and a
  non-UTF-8 media type; 400 problems for a missing member, a wrong type, a number out of
  range, a name too long and a cut-off body; 413 past the body limit; a body several times
  the connection buffer read whole; 507 once the eight slots are full; nothing kept after
  a refusal; three seeds of link faults. `sim/twin_limits.cpp` (6 cases): under a limit of
  4 passed by the twin, three plain connections held at once (a quarter kept for HTTPS), a
  fourth answered 503 with Retry-After and closed, the held ones then served and the next
  one too, `/metrics` filing the refusal in its `unknown` row; with the connection pool
  dry, a connection answered 503 at once (decision 0124: nothing waits for a buffer),
  counted in `no_buffer`, and served again once one ends; the default without a limit;
  `web::connection_limit` among the options or the default, 0 panicking, each port's
  reserve; the stack's limits for a limit and the options; the memory the boot line
  reports, and its flag past the RAM present.
- `hello_web_memory` (`sim/memory_test.cpp`): hello.cpp's table served as the hosts
  serve it, over simulated streams; per request the arena's pages and heap runs, from the
  default pool the router's `pull_body` frame and the connection's frames (exact under
  optimized Clang), each route's arena peak in bytes, every page given back; `/fail`'s
  frame in its arena. Its output is the showcase's memory table.
- `hello_web_pages_twin` (`sim/twin_pages.cpp`, 4 cases): the twin under a refusing page
  source (`sim::faulty_allocator`, decision 0113 item 11). A SYN that finds no buffer is
  dropped with no reset (and with SYN cookies answered by one, the returning ACK dropped
  too), a host with no page posts no receive buffer and backs off to 64 ms, a refused
  request arena is answered 503; in each the client is served once pages return, the work
  while refused is bounded (no spin), and the host then holds the pages, arena runs and
  TCP slabs of a twin never refused.
- `hello_web_twin_hyperv` (`sim/twin_hyperv.cpp`, 5 cases, with `sim/hyperv_link.hpp`):
  the cases of `hello_web_twin`, but for `sim/twin_ntp4.cpp`'s, and of
  `hello_web_h3_twin`, over a NetVSC adapter on the simulated VMBus host, started and kept
  as `hello_web_hyperv` does it; the frames crossed the adapter; the host's time read at
  boot; an adapter taken away and offered again serves on, and so does another one in its
  place; a host that keeps the adapter's channel has the machine reset, once, after a
  minute. Every case ends with a check that the guest broke none of the host's rules.
  x86-64 hosts only.
- `hello_web_events_twin` (`sim/events_twin_test.cpp`, the live log's cases in
  `sim/live_log_twin_test.cpp`, the site in `sim/events_twin.hpp`) and
  `hello_web_events_linux` (`tests/events_linux_test.py`): the twin's 50 cases include
  HTTP/1.1 on the HTTPS port named "HTTP/1.1 TLS", in a throw's line too, a request's end
  when its response's last byte is sent (at once for the greeting, with no "sending" step
  on a connection that stays open either, over TCP and TLS; after round trips with a
  "sending" step for `/big`, twice on one host), what `/big`'s send then waits on
  ("acknowledgment, 200 ms left"; nothing for the greeting), on a link losing 20 % the
  retransmission timer's deadline instead, once, and with a client that pauses its reads
  that wait's end ("resumed") at most once, before the response's end, a fetch's wait for
  the SYN-ACK on the fetch's operation ("SYN-ACK, 1.0 s left"), a request's "acked at"
  record (a round trip after its end, within the client's delayed-ACK bound; an aside,
  which `/log`'s sink writes and the console leaves out), a wait's end, which `/log`'s
  sink leaves out, its parent connection, an HTTPS connection as the parent of its
  handshake and of its request (a plain one beside it of its own), the handshake's one
  wait for the client's flights with its deadline, a split TLS record's wait on its
  connection and that wait's end (none for a record in one segment), a fetch's lookup as
  the fetch's child (two fetches at once each with its own), the mDNS address lines (every
  address advertised named after a gain, a loss and a mixed change, four long IPv6 ones
  among them, and each one lost; logged whole or not at all; a 63-byte hostname; no
  address left), the application's fetcher type selected only when a route binds it; an
  awaited answer and an awaited throw each logged once, an events route (`/ticks`)
  streamed through the host's logged handler, its quiet "streaming" status between its
  start and its end, its events in order and the request logged once when its stream ends,
  the live log (`/log`, with `web::live_log`) streaming each record in order as the
  console colours it with its sequence number as its id, a reconnecting client's
  Last-Event-ID resumed after (at the ring's last and oldest lines, past what it holds as
  `dropped N`, and an id it never wrote, out of range or not a number, as
  `dropped unknown`; over HTTP too), a stalled reader told `dropped N` while the logger
  runs on, a reader stalled at the TCP level (over HTTP and HTTPS) and one that stops
  acknowledging altogether (held until the 30 s write timeout) each while 300 other
  requests and a pipelined pair are served with no 503, a gone client's slot freed (its
  request logged from its address), the fetcher's lookup and its resolver following the
  lease's DNS server (given up, bound again), a TLS handshake and a refused one in the
  log, the status line's kiss timed on a clock the test sets (kept while not synchronized,
  then `status_kiss_shown` from its arrival), a console line's time as it was when logged
  (the RTC's, marked, though NTP's came before the console printed it); on Linux the
  realtime clock's Date on both schemes, and `/fetch` by name over IPv4 though the name
  has an AAAA record. `hello_web_events_qemu` (`tests/events_qemu_test.py`), on x86-64 and
  AArch64, runs the native image with DHCP-selected DNS and a real HTTP upstream. It
  checks the copied upstream Date body, an awaited throw logged once as 500 followed by a
  successful fetch on the same connection and on a new connection, refusal and resolver
  failure yielding 502 followed by recovery, `/ticks`, and repeated `/log` connections
  closed by the client. The credentialed HTTPS listener serves too. The image selects the
  display without `web::zoned_display`, so its screen is the text grid's log, and the test
  checks its screendump (q35's VGA at 1280x800, AArch64's ramfb) against the console's
  lines pixel for pixel. Without `web::ntp`, UEFI selects no clock and sends no Date
  header on either scheme; Linux uses realtime. Outgoing HTTPS fetch remains covered by
  web and web-app only. `hello_web_events6_linux`, the same program built with
  `HELLO_EVENTS_IPV6` (`hello_web_events6`: it passes `web::ipv6` and takes
  `web::fetcher6`): the fetch asks AAAA through resolv.conf's IPv6 server and connects
  over IPv6, and to the A record's address when IPv6 refuses. `hello_web_events6_qemu`
  (`tests/events_qemu_test.py --ipv6`, x86-64 and AArch64), that image on the UEFI host in
  an IPv6 lab whose lease names no DNS server: `upstream.test` asked of the DNS server
  stateless DHCPv6 names, fetched over IPv6 from the SLAAC address, then over IPv4 once
  the upstream listens on IPv4 alone. `hello_web_uncovered_linux`
  (`tests/uncovered_linux_test.py`), the program built with `HELLO_EVENTS_UNCOVERED`: the
  Linux host panics at start, its leaf not covering `uncovered.local`, and serves nothing.
  `hello_web_events6_twin` (`sim/events6_twin_test.cpp`, 5 cases), that program on the
  simulated host: a dual-stack fetch's AAAA and A lookups both the fetch's children, a
  name with an AAAA record alone fetched over IPv6 from the SLAAC address, one with an A
  record alone over IPv4, with no DHCPv6 server the lease's DNS server at its mapped
  address, and on an IPv6-only segment the DNS server DHCPv6 names.
  `hello_web_events_refused_0` to `_2` (`tests/events_refused.cpp`, compile-only):
  `host_events` takes a sink with the two-argument UTC setters or none, and refuses one
  whose `set_utc_offset` or `set_approximate_utc_offset` takes the offset alone.
  `hello_web_display_out` (`tests/display_out_test.cpp`, 2 cases): the UEFI host's
  `web_host::display_out` under `host_events` hands each clock change (the RTC's time,
  then NTP's) to the display's marked sink with its instant, so a line logged before NTP's
  time and drawn after it keeps the RTC's marked time; without a display nothing is drawn.
  `hello_web_console_queue` (`tests/console_queue_test.cpp`, 5 cases): the UEFI console's
  queue holds the option's `console_records` from the page heap and gives them back, none
  for 0 or an option that is not valid, and the option's `valid()` takes 1 to the most a
  `size_t` holds. `hello_web_delivery` (`tests/delivery_test.cpp`, 23 cases): the event
  log's request ends over TLS, against a scripted TCP stream and TLS state: two pipelined
  responses sealed together end at their seal's TCP place, a response sealed apart at its
  own inside a write carrying both, one written by the pump before it was told, a write
  taking part of the records, a frame TCP sends inside the pump's write, a seal taking
  part of what is held, and a close ending what the pump holds; "sending" said of what the
  window keeps back and not of what waits for the turn's end or the next answer; the
  acknowledgments: one by the first frame whose mark reaches the last byte, two responses
  and a reused slot each by its own, none after a close (the connection's or its
  transport's) or for a response never sent; no memory for the record or for the
  connection's coroutine, each refused once; 1,000 connections' answers in one turn, four
  looks for each; 200 answers of one connection, two looks for each; an answer that is not
  written yet, for which nobody waits until it is, and which ends with its connection; and
  the TLS reads' waits told once per run (the flights, a record's rest
  and its end); and a response its TCP stream holds unsent telling what its send waits on
  once, at its sending step (a closed window with its deadline, then acknowledgments with
  none), nothing on a reused slot whose stream cannot say, and no reader of the stream
  left once the watch follows a told transport. `hello_web_fetcher6_refused_0` to `_2`
  (`tests/fetcher6_refused.cpp`, compile-only): `web_host::fetcher_of_set` takes each
  pairing the hosts accept, and refuses `web::fetcher6` without `web::ipv6` and
  `web::fetcher` with it. `hello_web_events_h2_twin` (`sim/events_h2_twin_test.cpp`, 11
  cases), the program built with `HELLO_EVENTS_H2`: port 80 announces
  `h2=":443"; ma=86400` by Alt-Svc, an error answer too, and the HTTPS port nothing, no
  ALTSVC frame over HTTP/2 either (decision 0108 item 17); the host's server bounds a
  request's receipt; a live-log stream over HTTP/2 logged when the connection's end stops
  it, from the client's address, and as its client's reset arrives while the connection
  stays; each request of two interleaved streams ends when the TLS
  record holding its response's last byte is sent (`/`'s, sealed with `/big`'s first
  frames, a round trip after the first segment); a response its client's stream window
  holds back tells "stream's window" once, with the reset's deadline, on its own request,
  and "resumed" once, a round trip after the client reopens it. `hello_web_events_h3_twin`
  (`sim/events_h3_twin_test.cpp`, 5 cases), the program built with `HELLO_EVENTS_H3`
  (web::h3, no web::ipv6), simulated host only: HTTP/3 on an IPv4-only UDP socket, the
  QUIC connection, its handshake and its requests logged with the client's IPv4 address
  (`quic_peer`'s IPv4 path); the limit `web::h3::buffer_bytes` at the least that it can
  be; and the datagrams of a crowd, which the socket holds while the core works.
- The QEMU tests below share a lab, `tests/hello_lab.py`: a namespace with tap0, dnsmasq
  and chronyd, the image's boot command, and its console, a file whose path each test
  prints first and which stays when the test fails or is killed at its time limit. Each
  script takes `--keep-console FILE`, which keeps a passing run's console too, `--cpu`,
  `--expect TEXT` and `--rtc`: `none:WHY` for a machine whose time comes from its host
  and which has none (platforms/hyperv-x86_64), or a DATE for QEMU's RTC. Checked
  without QEMU: `tools/tests/test_hello_lab.py` (`tests/dhcp_watch.py` too), its
  mutations beside it.
- `hello_web_link_local_qemu` (`tests/link_local_qemu_test.py`, labels netns and qemu):
  the image with no DHCP server, its console's and event log's link-local lines, the
  address as vtr.local by the in-tree mDNS querier and GET / on it; then dnsmasq, whose
  offer reaches the image by the BROADCAST flag, the link-local address given up for the
  lease (console and log) and GET / at the lease, every ARP packet from the link-local
  address broadcast; then the carrier gone and back (QEMU's `set_link`), in the event log,
  the lease confirmed and GET / again (kvm-x86_64 37 s).
- `hello_web_qemu` (`tests/hello_qemu_test.py`, labels netns and qemu): the image in a
  network namespace, dnsmasq leasing the address, sending RAs, answering stateless DHCPv6
  and `pool.ntp.org` (A and AAAA) with the host, where chronyd serves its clock on both
  families (`tests/ntp_peer.py`); the address found as vtr.local; the routes, `/fail`'s
  and `/fail/plain`'s pages (their frames and types named from the image's embedded table,
  `take(...)`, `ship(...)` and `fail_plain()` among them, then `ship(...)`, `fail(...)`,
  the router's `pull_body` and the rest down to `run_detached` marked awaited, each frame
  classed: the application's starred and shaded, the platform's muted, under the legend;
  and the image line), each then a request on that connection and on a new one; `/now`
  NTP's time within 2 s as JSON, its offset within 2 s and its age under a day, with Date
  (the RTC's, `"quality":"rtc"` alone, before, without Date, when the run asks before NTP
  set the clock; the log's lines stamped `~` until then), `/ntp` with the IPv6 source,
  `/metrics` over HTTP and HTTPS (the stack's counters, a handshake over HTTPS, the DHCP
  lease acknowledged, the mDNS name probed and announced, the memory object), `/log.js`
  and the first events of `/log` over each (named for their levels); the SLAAC address
  from the console, GET / with curl -6 to it, vtr.local's AAAA records holding it and its
  A record the lease, asked over IPv4 and IPv6; with chronyd and dnsmasq stopped, `/now`
  still the time (holdover), and one ready line by vtr.local on the console; DNS-SD's
  `_http._tcp` and `_https._tcp` by dig; the printed fingerprint the served certificate's,
  reissued for the SLAAC address, verifying for the leased one; the routes through curl
  pinning the key over HTTP/1.1 and HTTP/2, over IPv4 and IPv6, `/cert`, POST /items as
  JSON over each version (201, read back), a bad item (400 and its problem) and a text
  body (415), then over Python's TLS; with `--h3`, aioquic (`tests/h3_client.py`,
  `tests/h3_fetch.py`) GETs `/`, `/items/1`, `/items/9`, `/metrics` and the dashboard over
  HTTP/3 on one connection pinning the key, both Alt-Svc values checked, HTTP/2's ALTSVC
  frame read raw at each address (`tests/h2_altsvc.py`) and a client following Alt-Svc
  from curl's HTTP/2 answer to HTTP/3, then decision 0222's curl `--http3-only` over the
  routes on one QUIC connection at each address and its `--alt-svc` follow from TCP to
  HTTP/3 (kvm-x86_64 20.9 s, qemu-aarch64 24.3 s for the whole test); each handshake's log
  line with its ALPN; it prints the ready time since power-on (kvm-x86_64: 7 to 17 s on a
  loaded machine, most of it OVMF and the link). On a display (q35's VGA at 1280x800,
  AArch64's ramfb at 800x600) the event log's lines are on the console and the QMP
  screendump equals, pixel for pixel, the grid those coloured lines draw
  (`tools/test-runner/screen_text.py --console`), its status line read back from the
  pixels and matched (naming chronyd's address as its server wherever the display's
  columns hold it: q35's VGA, not the 100 of AArch64's ramfb); `--save-screen PNG` or
  `$VTR_SAVE_SCREEN_DIR` keeps it, with a copy zoomed twice. Last, after 3 s idle,
  `/metrics`' memory gauges: the page heap's pages held, the default pool's chunks, each
  host and service pool listed in order (none unlisted) with its buffers held and leased,
  printed, and the request arenas back to their spare.
- `hello_web_qemu_no_rtc` (kvm-x86_64, 44 s): QEMU's RTC at 2000-01-01, which the clock
  refuses as implausible (`--rtc`), and no DHCP server until `/now` at the link-local
  address has answered 503 with Retry-After and no Date, and the console has its
  warning, and the display (q35's VGA) shows it: the screendump is the grid the console's
  lines draw, the 503's line on it, the status line with no address, the uptime and NTP
  not synchronized. Once the image has bound its 169.254/16 address, dnsmasq (pinging
  before it offers) starts 2 s before the client's next DISCOVER may leave, read from tap0
  (`tests/dhcp_watch.py`); then the lease within 18 s, its REQUEST from 0.0.0.0 (RFC 2131
  4.1) as tap0 shows it, and NTP's time.
- `hello_web_qemu_dns6` (kvm-x86_64, 13 s): the same lab with a lease that names no DNS
  server, so the image finds pool.ntp.org through DHCPv6's alone: the routes, then `/now`
  NTP's time from the IPv6 source.
- `hello_web_qemu_dns6_late` (kvm-x86_64, 18 s): as `hello_web_qemu_dns6`, but
  dnsmasq sends no RA and answers no DHCPv6 until the routes have answered, so only the
  host's IPv6 hook tells the NTP part of the server, and the responder, waiting with
  nothing due, of the SLAAC address: its set marks it added and it probes again within
  5 s of dnsmasq's first RA, which the test waits 15 s for at most. The RAs start once
  every claim of the responder's on the console has ended.
- `hello_web_qemu_ipv6_code` (kvm-x86_64, 19 s): dnsmasq ignores DHCPv4, so the image
  binds a 169.254/16 address; the display's scan code, read back from a screendump, holds
  `http://[` and the SLAAC address `]/` (version 3), not the link-local IPv4 address the
  status bar shows.
- `hello_web_qemu_dns4` (kvm-x86_64, 14 s): an IPv4-only lab (no RA, no DHCPv6), so only
  the host's address hook tells the NTP part of the lease's DNS server: the routes, then
  `/now` NTP's time from the IPv4 source.
- `hello_web_qemu_mdns_conflict` (kvm-x86_64 14 s, qemu-aarch64 23 s): an IPv4-only lab
  where another responder (`tests/mdns_rival.py`) holds vtr.local's A record first, so
  once leased the image takes vtr-2.local (RFC 6762 9): a fresh ready line by vtr-2.local,
  after the one by vtr.local when the image served that first, one per name; vtr-2.local
  resolves to the lease by mDNS and by unicast; the leaf the console printed last is the
  one served and names vtr-2.local alone; TLS asking for vtr-2.local (SNI) verifies it by
  that name and GET /cert serves its fingerprint; TLS asking for vtr.local is refused, and
  vtr.local is the rival's (hello_web_twin's conflict case, end to end).
- `hello_web_serve_uefi`: `tools/run.py hello-web` in serve mode, GET /, Ctrl-C.
- `hello_web_serial_stall_qemu` (`tests/serial_stall_qemu_test.py`, kvm-x86_64, 12 s):
  the serial port on a one-page pipe whose reader stops; once QEMU's 16550 has filled it,
  GETs are answered as fast as with the reader running (the event log's paced console;
  the console that polled the UART per byte answered nothing for 20 s), and after the
  reader resumes, GET / is logged and the lost lines are reported. Not on AArch64: QEMU's
  PL011 blocks the CPU's thread in its write.
- `hello_web_linux` (`tests/hello_linux_test.py`, label netns): the Linux process in an
  unprivileged network namespace with its own mounts (resolv.conf naming dnsmasq on
  127.0.0.1, chronyd named pool.ntp.org); `/now` 503 then the time within 2 s, `/ntp` as
  text and as JSON (Vary: Accept), `/metrics` with `mdns` and no `ip`, `tcp` or `dhcp`,
  and its memory gauges (the run's pools, the page heap's but under the sanitizers); the
  routes, each with a Date field, over HTTP and over HTTPS from the same table, the
  certificate the printed one, naming 127.0.0.1, curl pinning its key over HTTP/1.1 and
  HTTP/2 (`tests/self_signed_check.py`), `/cert`, and the same POSTs as on QEMU; with
  `--h3`, QEMU's HTTP/3 checks from 127.0.0.1 and ::1 on UDP 8443, and curl with HTTP/3
  (decision 0222; exit 77 without it) over HTTP/3 alone and following Alt-Svc; `/fail`'s
  and `/fail/plain`'s pages with their traces by function name, each then `/` again;
  SIGTERM's exit 0; `hello_web`'s event log on stderr: plain on a pipe (the pool's lookup,
  the source added and the step among the lines, and mDNS's no-default-route notice),
  coloured on a pty, plain on a pty with `NO_COLOR`. Early failures report the client
  operation phase and the remaining server event log (last 4000 characters).
  With `--keep` it makes no checks: the host stays up in its namespace until Ctrl-C, and
  the script prints the commands that run curl and `tests/h3_client.py` beside it, to
  repeat one request (`tools/tests/test_hello_linux_keep.py`).
  `host_https_diagnostics` checks these diagnostics with forced failures; its fixtures and
  mutations live in `examples/web-app/tests/host_https_diagnostics_test.py` and
  `examples/web-app/tests/host_https_diagnostics_mutations.json`.
- `hello_web_h3spec_quic` and `hello_web_h3spec_http3` (`tools/interop/h3spec.py`, label
  netns, a few seconds each; decision 0220): h3spec 0.1.15's QUIC and HTTP/3 groups
  against the Linux process's UDP 8443 in a namespace (`--h3-connections 64`), every case
  passing but the findings and the pending 0-RTT case the driver lists; exit 77 without
  the pinned binary.
- `hello_web_qns` (`qns/qns.cpp`): hello-web's HTTP/3 path (web-host's `h3_service`) on
  an io_uring UDP socket serving a directory's files, the server of the QUIC interop
  runner's http3 case (decision 0221 amendment A1); the route is the program's, a
  streaming handler (`qns/www_name.hpp` names what it serves). `hello_web_qns_names` (5
  cases) checks the names; `hello_web_qns_files` (`tests/qns_test.py`, about 1 s) fetches
  two files, a HEAD and eight refused targets with curl over HTTP/3 (exit 77 without it);
  `quic_runner_quic_go_http3` and `quic_runner_ngtcp2_http3` (label interop-runner, about
  14 s each) run the case against each peer.
- `hello_web_linux_routed6` (`tests/hello_routed6_test.py`, label netns, 10 to 13 s): the
  Linux process in a namespace of its own behind a router namespace whose RAs give it a
  SLAAC address and a default route; GET / to that address, and NTP over IPv6 through the
  router (resolv.conf naming an IPv6 server alone, pool.ntp.org an AAAA record on another
  prefix): the lookup, the source and the step in the event log, `/now` 200.
- `hello_web_now_linux` (`tests/now_linux_test.py`, label netns, about 2 s): `/now` when
  the NTP names get no answer, a failure or a late one. `--dns-timeout-ms` refuses values
  out of 10 to 60000; then five Linux processes at once, with a 250 ms resolver timeout
  (60000 for NXDOMAIN), each in a mount namespace of its own whose resolv.conf names a
  name server on lo answering pool.ntp.org NXDOMAIN, SERVFAIL, REFUSED, never, or 1.5
  timeouts late (the retry's answer taken). `/now` is 503 with no Date: Retry-After 1
  while the lookup is in flight, the pool's next lookup (64) once `/ntp` shows it failed;
  the late answer's source in `/ntp`; `/` still served; the server sees the questions one
  lookup asks (time.home.arpa and pool.ntp.org, AAAA then A, twice each when failed or
  unanswered) and no more; the event log's `dns` lines; SIGTERM's exit 0.
- `hello_web_fetch_timeout_linux` (`tests/fetch_timeout_linux_test.py`, label netns, under
  a second): `--dns-timeout-ms 100` on the fetcher's resolver. `hello_web_events` with
  resolv.conf naming a server that never answers: `/fetch` 502 within 2 s (the default
  would take 6 s), upstream.test's A asked twice 100 ms apart, the event log's timed-out
  line, SIGTERM's exit 0.
- `hello_web_mdns_linux` (`tests/hello_mdns_linux_test.py`, label netns, about 5 s): the
  Linux process on a dummy eth0 with a default route, avahi-daemon on port 5353 first; the
  ready lines by the name, vtr.local's A and AAAA records (a tentative address and lo's
  left out), a unicast query over IPv6, a legacy query's unicast answer with IP TTL 255,
  avahi-resolve and avahi-browse (`_http._tcp` and `_https._tcp` with their ports), the
  self-signed leaf naming vtr.local, GET / at the address, and the address moved (the
  default route kept) and announced within 5 s, every response with TTL 255, every IPv6
  response by eth0 (a second dummy holds the route for ff02::fb) with hop limit 255, and
  no ready line after the first ones.
  `hello_web_mdns_linux_conflict`: once the ready lines by vtr.local are out, the rival
  holds vtr.local, from a second address on eth0 (the responder drops what comes from its
  own), beside avahi-daemon, and the default route goes and comes back, so the host probes
  again: fresh ready lines by vtr-2.local, then the checks `hello_web_qemu_mdns_conflict`
  makes, the unicast queries sent over IPv6.
- `hello_web_services_linux` (`tests/services_linux_test.py` on `tests/services_app.cpp`,
  `hello_web_services`, Linux alone: `web::test_services` and `web::mdns` without
  `web::ipv6`; about 5 s): discard and chargen (RFC 864's lines checked), the mDNS notices
  with no default route and with `--interface nosuch0`, with `--interface eth0` a unicast
  query over IPv4, multicast leaving by eth0 though the multicast route leads to eth1, the
  name probed again after a link flap, the refusal (exit 1, the line naming
  CAP_NET_BIND_SERVICE) when setpriv drops the capability, and the one (exit 2) when
  RLIMIT_NOFILE is a descriptor too small for `web::connection_limit`.
- `hello_web_many_linux` (`tests/many_linux_test.py` on `tests/many_app.cpp`,
  `hello_web_many`, Linux alone, without a connection limit; 7 s): 3,000 connections held
  at once over loopback, their requests all waiting for the process at the same moment,
  more than its completion queue has entries, each served, a request served again after
  they close, and SIGTERM's exit 0 (decision 0124: the ring's table and buffers grow with
  the connections); with 300 descriptors, 170 held and each of a burst of 400 more told
  503; with none for a connection, exit 2; and a client that reads none of its answers
  holds the process's end for the host's 5 s, not for the server's `write_timeout`.
  `hello_web_interface` (`tests/interface_test.cpp`, 6 cases): the host's reading of
  rtnetlink link messages. `hello_web_lease_resolver` (`tests/lease_resolver_test.cpp`, 6
  cases): the UEFI host's lease resolver over a scripted lease, before a lease (no_servers
  without asking, reported), after one and after it is given up, and the operation a
  lookup is for carried to its report, its waits with it.
- Footprint gates, what `hello_web` selects: `hello_web_footprint_https` (the TLS server,
  the DRBG, the host's server, HTTP/2's server and `/cert`, and no TLS client),
  `_mdns_ipv6` (on UEFI the responder, the DHCPv6 client, the address watch and the
  stack's IPv6; the Linux process the responder and its own `mdns_part`, none of the
  rest), `_ntp` (the NTP client, pool, service and clock), `_event_log` (the logger, its
  console sink and on UEFI the display's sink), `_error_page`; and
  `hello_web_footprint_given_credentials`, `hello_web_events` given credentials: the TLS
  server and nothing of the self-signed identity or x509's writer. What it does not, on
  tests/hello-minimal's `hello_minimal`, the table with no option:
  `hello_minimal_footprint_no_<part>` for tls, x509_writer, h2, mdns, ipv6, ntp, log,
  display, trace, test_services and fetch.
- Mutations: `tests/mutations.json`.
