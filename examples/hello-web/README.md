# hello-web

The one-screen REST hello world: `hello.cpp` (46 lines) serves a greeting, items by id
(404 for an unknown one), `/now`, the Date field of `example.com`'s answer fetched by
name (504 when DNS or the server does not answer in time, 502 when anything else fails),
and two routes that fail: `/fail` raises a `vtr::failure`, `/fail/plain` throws an
exception of its own whose what() holds markup.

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
time, each DNS answer of `/now`'s lookup, and on the image the lease and the carrier, at
info and above. On Linux they go to stderr, coloured on a terminal and plain otherwise
(or with `NO_COLOR`); on the image to the serial console in colour, and when the firmware
has a display, to the screen too: the same lines in the same colours under a status line
(the address, uptime, requests served). `hello_web` is built with `vtr_app(... EVENT_LOG
DISPLAY)`; `hello_web_https` and `hello_web_mdns` link none of the log.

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

### mDNS

`mdns/hello_mdns.cpp` asks for mDNS the same way (decision 0104): it includes
`<vtr/web/mdns.hpp>` and calls `web::run<api>(store{}, web::mdns("vtr"))`; the host
answers for vtr.local, advertises `_http._tcp` and prints the ready line once the name is
announced. It builds as `hello_web_mdns` on the UEFI and simulated hosts (the Linux host
has no mDNS part).

Under `tools/run.py`'s QEMU serve mode (user networking) the image leases 10.0.2.15 and
its DNS server is slirp's 10.0.2.3; `/now` there is untried (the tests use the netns lab).

## Verification

- `hello_web_twin` (`sim/twin_test.cpp`): hello.cpp on the simulated host with a scripted
  DNS server and upstream: the routes; `/now`'s 200 with the upstream's Date; 502 for
  NXDOMAIN, a truncated answer, SERVFAIL and a refused connection; 504 for a silent DNS
  server and a silent upstream; four `/now` at once; three seeds of loss, duplication and
  reordering; a stop while `/now` waits; `/fail`'s page with its trace naming the raise and
  `fail()`, then the next request served on that connection and on a new one;
  `/fail/plain` escaped in HTML and as is in text, its trace naming `fail_plain()`; the
  event log's lines: each request at its level, a throw as an error, `/now`'s DNS answer
  and its NXDOMAIN, the hooks cleared when the host ends (17 cases,
  `router_stats::no_room == 0` in each).
- `hello_web_qemu` (`tests/hello_qemu_test.py`, labels netns and qemu): the image in a
  network namespace, dnsmasq leasing the address and answering `example.com` with the
  host, where a test server answers; the routes, `/fail`'s and `/fail/plain`'s pages (their
  traces as addresses), each then a request on that connection and on a new one, `/now` 200, 502 with the upstream
  stopped, 504 with dnsmasq stopped; it prints the ready time since power-on (kvm-x86_64:
  about 12 s, most of it OVMF and the DHCP address probe). On a display (q35's VGA at
  1280x800, AArch64's ramfb at 800x600) the event log's lines are on the console and the
  QMP screendump equals, pixel for pixel, the grid those coloured lines draw
  (`tools/test-runner/screen_text.py --console`), its status line read back from the
  pixels and matched; `--save-screen PNG` or `$VTR_SAVE_SCREEN_DIR` keeps it, with a copy
  zoomed twice.
- `hello_web_serve_uefi`: `tools/run.py hello-web` in serve mode, GET /, Ctrl-C.
- `hello_web_linux` and `hello_web_https_linux` (`tests/hello_linux_test.py`, label
  netns): the Linux process in an unprivileged network namespace; the routes, each with a
  Date field, over HTTP and (the second) over HTTPS from the same table, the second's
  certificate the printed one, naming 127.0.0.1, and curl pinning its key over HTTP/1.1
  and HTTP/2 (`tests/self_signed_check.py`), and `/cert`; `/fail`'s and
  `/fail/plain`'s pages with their traces by function name (the second: bare 500s), each
  then `/` again; SIGTERM's exit 0; `hello_web`'s event log on stderr: plain on a pipe,
  coloured on a pty, plain on a pty with `NO_COLOR`.
  `/now` is not asked: the namespace has no name server.
- `hello_web_https_twin` (`sim/https_twin_test.cpp`): `hello_web_https` on the simulated
  host; the same routes over HTTP, HTTPS/1.1 and HTTPS/2 (the client pinning the key the
  host made), the router's and the server's counters shared by all, `/now` over both
  versions (two at once on HTTP/2), the leaf naming the address and `/cert` serving its
  fingerprint and pin, a wrong pin and a client offering only `h3` refused before any
  request, three seeds of link faults (7 cases).
- `hello_web_https_qemu`: `hello_web_https` in the namespace lab; the printed fingerprint
  is the served certificate's, which verifies for the leased address; the routes through
  curl pinning the key over HTTP/1.1 and HTTP/2, `/cert`, then over Python's TLS.
- `hello_web_mdns_twin` (`sim/mdns_twin_test.cpp`): `hello_web_mdns` on the simulated
  host; vtr.local resolved by a legacy unicast query once announced (three probes), then
  GET /; another name unanswered; three seeds of loss and duplication (3 cases).
- `hello_web_mdns_qemu`: the image in the namespace lab; the ready line names vtr.local,
  which resolves to the leased address.
- `hello_web_footprint_no_tls`, `_no_h2`, `_no_mdns`, `_no_test_services`: `hello_web`
  holds no TLS, X.509, cryptographic or DRBG code and no HTTPS server, no HTTP/2, no mDNS
  responder, and no discard or chargen; `hello_web_https_footprint`: `hello_web_https`
  holds the TLS server, the DRBG, the host's server, HTTP/2's server and the self-signed
  issuer, and no TLS client; `hello_web_mdns_footprint`:
  `hello_web_mdns` holds the responder and no TLS or test services;
  `hello_web_footprint_event_log`: `hello_web` holds the logger, its console sink and on
  UEFI the display's sink; `hello_web_https_footprint` and `hello_web_mdns_footprint`
  also forbid the log and the text grid.
- Mutations: `tests/mutations.json`.
