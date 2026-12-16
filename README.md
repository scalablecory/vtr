# vtr

C++23 systems libraries written from scratch: an executor, io_uring, a TCP/IP stack, DHCP,
DNS, mDNS, HTTP/1.1 and HTTP/2, TLS 1.3, storage and device drivers. Each library builds
and ships on its own, and they also compose into an application image that boots
directly on a virtual machine, with no operating system underneath it.

> **This project is purely vibe-coded.** It was written by AI agents. Some areas have had
> more guided input than others. No code has been reviewed by a person. Horrible bugs
> will exist. I make no claims about its quality or its fitness for any purpose. It is an
> experiment in large-scale, agent-centric development of a complex project.

## A web API that boots without an OS

This is the whole application: [examples/hello-web/hello.cpp](examples/hello-web/hello.cpp).

```cpp
#include <vtr/web/h2.hpp>
#include <vtr/web/https.hpp>
#include <vtr/web/ipv6.hpp>
#include <vtr/web/json.hpp>
#include <vtr/web/log.hpp>
#include <vtr/web/mdns.hpp>
#include <vtr/web/ntp.hpp>

namespace web = vtr::web;

struct item {
  std::optional<std::uint32_t> id;
  vtr::json::bounded<char, 32> name;
  static constexpr auto json = vtr::json::fields("id", &item::id, "name", &item::name);
};

struct store {
  item items[8] = {{0, "boot"}, {1, "serve"}, {2, "ship"}};
  std::uint32_t count = 3;
};

std::string_view hello() {
  return "Hello from vtr!\n";
}

web::result<item, web::not_found_t> find(store& db, std::uint32_t id) {
  if (id < db.count)
    return db.items[id];
  return web::not_found();
}

web::result<web::created_with<item>, web::insufficient_storage_t> add(store& db, item posted) {
  if (db.count == 8)
    return web::insufficient_storage();
  posted.id = db.count;
  return web::created(db.items[db.count++] = posted);
}

web::result<std::string_view, web::unavailable_t> now(web::wall_clock& clock, web::arena& arena) {
  if (const auto time = clock.now())
    return web::format_time(*time, arena);
  return web::unavailable(clock.next_poll_s());
}

vtr::task<std::uint32_t> stocked(store& db) {
  co_return db.count;
}

web::handler_task<std::string_view> fail(store& db, web::arena&) {
  (void)co_await stocked(db);
  vtr::raise<vtr::state_conflict>(vtr::errc::closed);
}

struct oops : std::exception {
  const char* what() const noexcept override { return "<oops> & \"why\""; }
};

[[gnu::noinline]] std::string_view fail_plain() {
  throw oops{};
}

using api = web::routes<
  web::get<"/", hello>,
  web::get<"/items/{id}", find>,
  web::post<"/items", add>,
  web::get<"/now", now>,
  web::get<"/ntp", web::time_status_page>,
  web::get<"/cert", web::tls_identity_page>,
  web::get<"/fail", fail>,
  web::get<"/fail/plain", fail_plain>
>;

int vtr::platform::app_main() noexcept {
  return web::run<api>(
    store{},
    web::tls_identity{},
    web::https{},
    web::h2{},
    web::ntp("pool.ntp.org"),
    web::mdns("vtr"),
    web::ipv6{},
    web::error_page{},
    web::event_log{}
  );
}
```

Its build is one line:

```cmake
vtr_app(NAME hello_web SOURCES hello.cpp DEPS tls tls-stream crypto x509 random telemetry http2 mdns dhcp6 web-json TRACES EVENT_LOG DISPLAY)
```

### Reading it top to bottom

**Handlers are plain functions.** A handler's parameters say what it needs, and the
router supplies them: application state by type (`store&`), typed values from the path
(`std::uint32_t id`), and services the host provides (`web::wall_clock&`, the request's
`web::arena&`). Nothing is looked up by string at run time, and nothing is registered:
if a handler asks for something the application does not provide, it does not compile.

**`item`** is a type the API sends and receives as JSON. Its `json` member names each
field's JSON member and points at it; C++ has no reflection yet, so this one line is the
mapping, checked when it compiles (a duplicate or non-ASCII name, or a member under two
names, is an error).
`std::optional` makes `id` optional: a client posting an item leaves it out, and the
server fills it in. `json::bounded<char, 32>` is a name of at most 32 bytes held inside
the item, so reading one never allocates and a longer name is refused.

**`store`** is the application's state. It is passed to `web::run` by value, lives as
long as the server, and every handler that names `store&` gets the same object. It is a
plain struct; there is no base class or interface to implement. Its eight slots are all
the memory items will ever take.

**`hello`** returns text. A `std::string_view` becomes a `200 OK` with a `text/plain`
body.

**`find`** shows typed path captures and typed results. The `{id}` in `/items/{id}` takes
its type from `find`'s parameter, so `/items/abc` and `/items/-1` are answered `400 Bad
Request` before `find` runs. The return type, `web::result<item, web::not_found_t>`,
lists every answer the handler can give, here the item or a `404`; returning anything
else is a compile error, so the type is the handler's documentation. An `item` is
answered as `application/json` (`{"id":1,"name":"serve"}`), written straight into the
response's buffer.

**`add`** takes a request body. An `item` parameter on a `POST` route is read from the
body as JSON, and `add` runs only with a whole, valid item. A body of another media type
is answered `415 Unsupported Media Type`, and one that is not an `item`, `400 Bad
Request` with an RFC 9457 problem naming the first bad member as a JSON pointer:
`{"title":"Bad Request","status":400,"detail":"value of the wrong type","pointer":"/name"}`.
A body larger than the server takes is `413 Content Too Large`. `add` answers `201
Created` with the item and its new id, or `507 Insufficient Storage` once the store is
full.

**`now`** reads the time from the clock that `web::ntp` disciplines. `clock.now()` is
empty until the first NTP exchange sets the clock; until then the handler answers `503
Service Unavailable` with a `Retry-After` header naming the next poll, so a client knows
when to come back. Once set, it formats the time (`2026-12-15T10:20:30.123Z`, RFC 3339)
into the request's arena: memory owned by this one request and released when the
response has been sent, so a handler never allocates from a heap or worries about
freeing.

**`fail` and `fail_plain`** throw on purpose, to show what a failure looks like. `fail` is
a coroutine: a handler returning `web::handler_task` may `co_await` (here `stocked`, a
`vtr::task`), and it asks for the request's `web::arena&`, which holds its frame. After
the await it raises one of vtr's own failure kinds with a code, and the page shows, after
the stack the throw ran on, the coroutines the exception left, marked `(awaited)`: `fail`,
the router and the connection that awaited it. `fail_plain` throws an ordinary C++
exception from a plain function, whose message contains `<`, `&` and `"` to show they are
escaped on the page. C++ exceptions work in every build, the bootable image included: the
project carries its own unwinder and C++ runtime for it. `[[gnu::noinline]]` keeps
`fail_plain` as its own frame, so the stack trace names it.

<img src="examples/hello-web/docs/error-page-fail.png" alt="The error page for GET /fail: 500 Internal Server Error, the exception vtr::state_conflict, its code and what(), the stack trace and the coroutines awaiting" width="374"> <img src="examples/hello-web/docs/error-page-fail-plain.png" alt="The error page for GET /fail/plain: the exception oops, its what() with markup escaped, and the stack trace" width="374">

*`/fail` and `/fail/plain` in a browser, served by the booted image under QEMU: the
exception's type, its code and `what()` (escaped), and the stack trace of the throw, named
from the image's own table, then for `/fail` the coroutines it left. Taken by
`tools/screenshots/screenshots.py`; the build is in
[examples/hello-web/docs/README.md](examples/hello-web/docs/README.md).*

**`api`** is the route table, and it is a type. Each `web::get<pattern, handler>` or
`web::post<pattern, handler>` is one route. The table is turned into matching code at
compile time, the equivalent of a hand-written `switch` over the path's characters; two
routes that overlap are a compile error. HEAD requests, `405 Method Not Allowed` with an `Allow` header, and `OPTIONS` are
answered from the same table. `web::time_status_page` is a handler the library provides:
it shows the NTP service's state the way chrony's `tracking` and `sources` do.
`web::tls_identity_page` is another: it shows the server certificate's SHA-256 fingerprint
and its key's pin.

**`app_main`** is the program's entry point on every host, and `web::run` starts the
server. Its first arguments are the state: `store`, and `web::tls_identity`, through which
`/cert` reads the certificate the host made. Each further argument turns on one service.

- `web::https{}`: serves the same route table on port 443 over TLS 1.3, written from
  scratch in this project like everything under it: the handshake, the record layer, the
  ciphers, and the X.509 code. Given no certificate, the host issues itself one at boot:
  a P-256 key from the machine's entropy, and a certificate naming `vtr.local` and each
  address the host holds, issued again when an address changes. Its SHA-256 fingerprint
  and key pin are printed on the console, so a client can pin it (`curl
  --pinnedpubkey`), and `/cert` serves both.
- `web::h2{}`: HTTP/2 beside HTTP/1.1 on port 443. The client picks one in the TLS
  handshake (ALPN, `h2` or `http/1.1`); the same route table answers both, and nothing in
  a handler says which version carried its request.

- `web::ntp("pool.ntp.org")`: finds NTP servers through DNS and keeps the clock set and
  disciplined: a large error is stepped out, a small one slewed, and a server that refuses
  service or disagrees with the others is replaced from the pool. In a UEFI image the
  clock starts from the machine's real-time clock.
- `web::mdns("vtr")`: answers as `vtr.local` on the local network, and advertises the
  server through DNS-SD (`_http._tcp`, and `_https._tcp` with `web::https`), so `curl
  http://vtr.local/` works without any DNS setup.
- `web::ipv6{}`: takes an IPv6 address without a server (SLAAC), DNS servers from
  DHCPv6, and listens on both IPv4 and IPv6 through one dual-stack socket per port. NTP,
  DNS and mDNS then work over either family.
- `web::error_page{}`: a `500` becomes a page showing the exception and the stack trace
  of its throw, as HTML or text according to the request's `Accept` header. It is opt-in
  because it shows internals.
- `web::event_log{}`: a color-coded, scrolling log of what the server does (leases,
  addresses, NTP steps, each request with its status and time), on the serial console
  and, in a UEFI image, on the screen under a status line with the address, the time
  (uptime until NTP sets the clock, then UTC), the request count and the clock's offset.

  ![The event log on the QEMU display, from boot through a mix of HTTP/1.1 and HTTP/2 requests](examples/hello-web/docs/event-log.gif)

  *The image's screen under QEMU, from boot: the lease, mDNS and the NTP pool's lookup,
  the clock stepped and the times turning to UTC, then HTTP/1.1 requests interleaved with
  HTTP/2 ones multiplexed on one TLS connection (one handshake line, then its requests),
  JSON posted and read, a 404, a 400 and the two failing routes in red. Each frame is a
  QMP screendump, exact to the pixel ([still](examples/hello-web/docs/event-log.png);
  the build is in [docs/README.md](examples/hello-web/docs/README.md)).*

Leave an argument out and its code is not in the program: each service is a separate
type chosen at compile time, not a run-time flag, and the build's footprint gates check
that a program without a service links none of it. JSON is the same: its code comes with
`<vtr/web/json.hpp>` and a handler that takes or returns a described type, and a program
without one links none of it. (The Linux process serves both families through
dual-stack listeners, the OS owning the addresses, and has no mDNS.)

The same file builds three ways:

| Build | What it is | Run it |
|---|---|---|
| `hello_web` (linux-gcc, linux-clang) | a Linux process on io_uring sockets | `tools/run.py hello-web --host linux --port 8080` |
| `hello_web.efi` (kvm-x86_64, qemu-aarch64) | a UEFI image with no OS, booted by QEMU | `tools/run.py hello-web --host uefi-x86_64 --port 8080` |
| `hello_web_sim` (hosted presets) | its simulated twin, a deterministic network in one process | `tools/check.py test hello_web_twin` |

A ctest test boots the image under QEMU on a lab network with DHCP, IPv6 router
advertisements, DHCPv6 and an NTP server. The image leases an address, takes an IPv6
address, sets its clock from NTP and serves each route over IPv4 and IPv6, on HTTP and
on HTTPS (curl pinning the certificate the image printed, over HTTP/1.1 and HTTP/2, an
item posted and read back among them); the test reaches it as `vtr.local` through mDNS
and reads its screen. The twin test covers the same routes on IPv4-only, IPv6-only and
dual-stack networks, adds packet loss, reordering and NTP servers that refuse or lie, and
posts each body `add` refuses and a ninth item.

### What is in the image

<!-- generated by tools/readme_image.py: do not edit by hand -->
`hello_web.efi` for x86-64 is **1,228,288 bytes**, 941,361 bytes of them code. Its
buffers and pools, which take no space in the file, are 10.9 MB. The file holds the code
grouped by role, then its data, its tables and its headers:

| Part | Contents | Size |
|---|---|---|
| Boot and platform | UEFI entry, x86-64 CPU and interrupts, ACPI, PCI, the RTC | 29.7 KB |
| Network driver | virtio-net | 16.5 KB |
| TCP/IP | Ethernet, ARP, IPv4, IPv6 with SLAAC, UDP, ICMP, ICMPv6, TCP | 137.8 KB |
| Address and name services | DHCPv4 and DHCPv6 clients, DNS resolver | 59.3 KB |
| mDNS | the `vtr.local` responder, over IPv4 and IPv6 | 51.4 KB |
| NTP | the pool, the clock discipline and its filter, the wall clock | 33.2 KB |
| TLS | TLS 1.3 server, its handshake and record layer, the stream over TCP | 134.6 KB |
| Cryptography | TLS 1.3's AEAD ciphers, key exchange and signatures, SHA-2, HMAC, the DRBG | 71.7 KB |
| X.509 | certificate parsing, and the writer of the certificate issued at boot | 21.0 KB |
| HTTP/2 | HTTP/2 server, HPACK | 69.6 KB |
| HTTP | HTTP/1.1 server, URI parsing | 70.5 KB |
| JSON | the reader and writer, typed binding, problem details | 14.9 KB |
| The web framework | routing, parameter binding, error pages, the host's services | 89.0 KB |
| Event log and screen | the log, its serial and screen sinks, the text grid and font | 49.6 KB |
| Exceptions | the in-tree unwinder and C++ runtime, stack-trace capture | 32.7 KB |
| Runtime | cooperative executor, allocators and pools, buffers, entropy, clocks, number formatting | 33.0 KB |
| Other | sorting, memory copies, compiler support | 17.7 KB |
| Code outside the symbols | alignment between functions, code with no symbol size | 9.3 KB |
| Read-only data | constants, strings, tables, the font | 83.1 KB |
| Unwind tables | what exceptions and stack traces unwind by (`.eh_frame`, `.gcc_except_table`) | 116.2 KB |
| Data | initialized variables | 12.7 KB |
| Function names (stack traces) | the name table elf2efi.py appends (`.vtrn`) | 50.9 KB |
| Relocations | the ELF's and the PE's (`.rela.dyn`, `.reloc`) | 21.4 KB |
| Headers and alignment | the PE headers, each section's padding to its file alignment, the ELF's dynamic-link remnants | 2.7 KB |
| **Total** | | **1,228.3 KB** |

The same greeting and items with no option, `hello_minimal.efi` (tests/hello-minimal),
is **314,880 bytes**.

These figures were measured on 2026-12-15 by `tools/readme_image.py`, from the symbol
table of the kvm-x86_64 build (Clang 20), with every option above selected.
<!-- end generated -->

The image has no kernel and no POSIX layer. It runs no threads and has no
general-purpose heap. Multitasking is cooperative, written as C++ coroutines. C++
exceptions work in the image: the tree carries its own unwinder and C++ runtime for it.

An application that doesn't ask for a feature carries none of its code: footprint gates
in the build check this, one per option, on the minimal program above, which asks for
none of them. HTTP/2 adds a frame pool of 16 buffers of 16,393 bytes (262 KB, in the
HTTPS server's buffers). That is four connections' worth, each holding its two frames and
two request bodies. curl's load held at most 3 of them, and the twin's 2. A further
connection waits for buffers rather than being refused.

## The project

- **Libraries first.** Each component has its own API, tests, fuzz targets, benchmarks and
  README. The HTTP stack is meant to stand as a library on Linux with io_uring for people
  who never boot an image.
- **An image is a composition.** A bootable application is the same libraries linked with
  native adapters (boot, CPU, interrupts, drivers) instead of hosted ones. No library
  depends on a platform.
- **Three implementations of each I/O abstraction.** Streams, datagrams, packet devices,
  block devices and clocks each get a Linux, a no-OS and a simulated implementation. An
  abstraction counts as settled only when all three pass one shared contract test suite.
- **Every composition has a simulated twin,** run in ctest with fixed seeds and injected
  link faults.
- **Strict pay-for-use.** A feature an application doesn't select adds no code, no state
  and no work.

Tested today, all on Linux and QEMU:
- the Linux host, on io_uring or on the native stack over a TAP device;
- x86-64 UEFI (`q35`, with virtio-net, e1000e or igb);
- AArch64 (`virt`, Raspberry Pi 3B and Zero 2 W through `raspi3b`, `xlnx-zcu102`);
- the microcontroller profiles, Cortex-M33 (`mps2-an505`) and RISC-V (`virt`).

Physical hardware and the clouds are the last phases of the plan. None of it is a
supported platform yet.

**Status.** Milestones M1 to M4 are declared: the web application on QEMU and Linux;
multicore; a second architecture; HTTPS on the project's own TLS. The roadmap is in
[PLAN.md](PLAN.md). No API is final, nothing is released, and no license is granted.

## Finding your way around

```text
libraries/   portable libraries by area: core io net platform time media security storage
             formats
hal/         everything that names an OS, device, hypervisor or firmware API
platforms/   composition roots: boards, images, the web hosts
examples/    applications: hello-web, the M1 web-app, and others
tests/       cross-library conformance, interoperability and simulation tests
benchmarks/  cross-library and end-to-end benchmarks
design/      architecture and the decision records
research/    the standards register, compliance matrices, studies of other projects
hardware/    board projects (KiCad, generated from Python)
tools/       build, test, lint, footprint and QEMU tooling
```

- [ARCHITECTURE.md](ARCHITECTURE.md): the concepts, the layers and the build shapes, in
  two screens.
- [libraries/README.md](libraries/README.md) and [hal/README.md](hal/README.md): every
  component by area, each linking to its own README.
- [examples/hello-web/README.md](examples/hello-web/README.md): the demo's builds,
  variants (HTTPS, mDNS) and tests.
- [examples/web-app/README.md](examples/web-app/README.md): the M1 application and its
  builds on every board.
- [design/decisions/README.md](design/decisions/README.md): every decision, with its
  reasoning.
- [research/README.md](research/README.md): standards and compliance matrices.
- [PLAN.md](PLAN.md): the roadmap; work items are in [plan/](plan/).
- [tools/README.md](tools/README.md): every tool.

## Building

There is one CMake preset per profile. Use the helper, which builds what a test needs and
runs it:

```sh
tools/check.py test hello_web_twin                 # the twin, on linux-gcc
tools/check.py build -p kvm-x86_64 hello_web       # the x86-64 UEFI image
tools/run.py hello-web --host uefi-x86_64 --port 8080   # boot it; curl localhost:8080
```

Hosted presets (`linux-gcc`, `linux-clang`, `linux-asan`, `linux-tsan`, `linux-fuzz`,
`linux-coverage`, `linux-fma`, `linux-aarch64`) build Linux executables. `kvm-x86_64`,
`kvm-x86_64-1core` and `qemu-aarch64` build UEFI images and run them under QEMU.
`qemu-aarch64-kernel` builds AArch64 kernel images for the board models. `qemu-cortex-m`
and `qemu-riscv32` build the constrained profile, which has no heap.

Toolchains:
- GCC 14 and Clang 20 on Linux;
- Clang 20 for the images;
- `arm-none-eabi` and `riscv-none-elf` GCC for the microcontrollers.

The language baseline is C++23. Testing runs in three tiers, under `tools/ci.sh`:
- `inner`: one module, under 5 minutes;
- `outer`: under 20 minutes;
- `last-line`: sanitizers, fuzzing and every preset, under 60 minutes.

## License

Not yet chosen. Until a license is added, no rights are granted to use, modify or
redistribute this work.
