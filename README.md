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
// hello.cpp: a REST API that builds as a Linux process, a bootable VM image and a twin.
#include <vtr/web/ipv6.hpp>
#include <vtr/web/log.hpp>
#include <vtr/web/mdns.hpp>
#include <vtr/web/ntp.hpp>

namespace web = vtr::web;

struct store {
  std::string_view items[3] = {"boot", "serve", "ship"};
};

std::string_view hello() { return "Hello from vtr!\n"; }

web::result<std::string_view, web::not_found_t> item(store& db, std::uint32_t id) {
  if (id < 3)
    return db.items[id];
  return web::not_found();
}

// The time from NTP (web::ntp below): 503, retry after the next poll, until it is set.
web::result<std::string_view, web::unavailable_t> now(web::wall_clock& clock, web::arena& arena) {
  if (const auto time = clock.now())
    return web::format_time(*time, arena);
  return web::unavailable(clock.next_poll_s());
}

// Failures: a vtr::failure, and an exception of the application's own. Each is a 500; with
// web::error_page passed to run (opt-in: it shows internals) the 500 is a page with the
// exception and the stack trace of its raise (noinline: the demo's trace names them).
[[gnu::noinline]] std::string_view fail() { vtr::raise<vtr::state_conflict>(vtr::errc::closed); }
struct oops : std::exception {
  const char* what() const noexcept override { return "<oops> & \"why\""; }
};
[[gnu::noinline]] std::string_view fail_plain() { throw oops{}; }

using api = web::routes<web::get<"/", hello>, web::get<"/items/{id}", item>, web::get<"/now", now>,
                        web::get<"/ntp", web::time_status_page>, web::get<"/fail", fail>,
                        web::get<"/fail/plain", fail_plain>>;

int vtr::platform::app_main() noexcept {
  return web::run<api>(store{}, web::ntp("pool.ntp.org"), web::mdns("vtr"), web::ipv6{},
                       web::error_page{}, web::event_log{});
}
```

Its build is one line:

```cmake
vtr_app(NAME hello_web SOURCES hello.cpp DEPS mdns dhcp6 TRACES EVENT_LOG DISPLAY)
```

The routes are matched at compile time. `/items/{id}` is parsed into an integer, and an
id that is not a number is answered with a 400 before the handler runs. Each feature is
one argument to `web::run`:

- `web::ntp("pool.ntp.org")`: the clock is set and disciplined from an NTP pool found
  through DNS. `/now` answers 503 with `Retry-After` until it is set; `/ntp` shows the
  sources and the clock's state.
- `web::mdns("vtr")`: the server answers as `vtr.local` (A and AAAA, over IPv4 and
  IPv6).
- `web::ipv6{}`: a stateless address (SLAAC), DNS servers from DHCPv6, and one
  dual-stack listener per port; NTP and DNS work over either family. (The Linux process
  serves IPv4 only, without mDNS, until the hosted IPv6 sockets land.)
- `web::error_page{}`: a 500 shows the exception and the stack trace of its throw
  (`/fail` and `/fail/plain` throw on purpose).
- `web::event_log{}`: a color-coded, scrolling log of what the server does (leases,
  addresses, NTP steps, each request), on the serial console and, in a UEFI image, on
  the screen, under a status line with the address, uptime, request count and clock
  offset.

The same file builds three ways:

| Build | What it is | Run it |
|---|---|---|
| `hello_web` (linux-gcc, linux-clang) | a Linux process on io_uring sockets | `tools/run.py hello-web --host linux --port 8080` |
| `hello_web.efi` (kvm-x86_64, qemu-aarch64) | a UEFI image with no OS, booted by QEMU | `tools/run.py hello-web --host uefi-x86_64 --port 8080` |
| `hello_web_sim` (hosted presets) | its simulated twin, a deterministic network in one process | `tools/check.py test hello_web_twin` |

A ctest test boots the image under QEMU on a lab network with DHCP, IPv6 router
advertisements, DHCPv6 and an NTP server. The image leases an address, takes an IPv6
address, sets its clock from NTP and serves each route over IPv4 and IPv6; the test
reaches it as `vtr.local` through mDNS and reads its screen. The twin test covers the
same routes on IPv4-only, IPv6-only and dual-stack networks, and adds packet loss,
reordering and NTP servers that refuse or lie.

### What is in the image

`hello_web.efi` for x86-64 is **691,200 bytes**: 557,599 bytes of code, 38,560 of
read-only data and 8,512 of data. Its buffers and pools, which take no space in the
file, are 7.6 MB. Grouped by role, the code is:

| Part | Libraries | Code |
|---|---|---|
| Boot and platform | UEFI entry, x86-64 CPU and interrupts, ACPI, PCI, the RTC | 23.2 KB |
| Network driver | virtio-net | 16.5 KB |
| TCP/IP | Ethernet, ARP, IPv4, IPv6 with SLAAC, UDP, ICMP, ICMPv6, TCP | 137.2 KB |
| Address and name services | DHCPv4 and DHCPv6 clients, DNS resolver | 59.3 KB |
| mDNS | the `vtr.local` responder, over IPv4 and IPv6 | 51.7 KB |
| NTP | the pool, the clock discipline, the wall clock | 32.5 KB |
| HTTP | HTTP/1.1 server, URI parsing | 40.8 KB |
| The web framework | routing, parameter binding, error pages, the host's services | 67.2 KB |
| Event log and screen | the log, its serial and screen sinks, the text grid and font | 48.2 KB |
| Exceptions | the in-tree unwinder and C++ runtime, stack-trace capture | 27.1 KB |
| Runtime | cooperative executor, allocators and pools, buffers, entropy, clocks | 21.1 KB |
| Other | sorting, formatting, compiler support | 26.9 KB |

These figures were measured on 2026-12-15, from the symbol table of the kvm-x86_64 build
(Clang 20), with every option above selected. The image has no kernel and no POSIX layer. It runs no threads and has no
general-purpose heap. Multitasking is cooperative, written as C++ coroutines. C++ exceptions work in the image: the tree carries its own unwinder and C++
runtime for it.

An application that doesn't ask for a feature carries none of its code: footprint gates
in the build check this, per option. HTTPS (`web::https{}`, the project's own TLS 1.3)
and HTTP/2 over it (`web::h2{}`) are two more arguments, built as `hello_web_https`:
without credentials the host issues itself a certificate at boot for its name and
addresses and prints its SHA-256 fingerprint. HTTP/2
adds a frame pool of 16 buffers of 16,393 bytes (262 KB, in the HTTPS server's
buffers). That is four connections' worth, each holding its two frames and two request
bodies. curl's load held at most 3 of them, and the twin's 2. A further connection
waits for buffers rather than being refused.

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
