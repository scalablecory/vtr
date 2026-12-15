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
#include <vtr/web/app.hpp>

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

// The time, from the Date field of example.com's answer: 504 when DNS or the server
// does not answer in time, 502 when anything else fails.
web::handler_task<web::result<std::string_view, web::status_of<502>, web::status_of<504>>>
now(web::fetcher& net, web::arena& arena, vtr::io::cancel_token stop) {
  const auto got = co_await net.get("example.com", 80, "/", arena, stop);
  if (got.status == web::fetch_status::ok && !got.date.empty())
    co_return got.date;
  if (got.status == web::fetch_status::resolver_timeout ||
      got.status == web::fetch_status::timed_out)
    co_return web::status_of<504>{};
  co_return web::status_of<502>{};
}

using api = web::routes<web::get<"/", hello>, web::get<"/items/{id}", item>,
                        web::get<"/now", now>>;

int vtr::platform::app_main() noexcept { return web::run<api>(store{}); }
```

The real file has two more routes, which throw on purpose. They show the 500 error page
and the stack trace it prints (`web::error_page`). Its build is one line:

```cmake
vtr_app(NAME hello_web SOURCES hello.cpp TRACES)
```

The routes are matched at compile time. `/items/{id}` is parsed into an integer, and an
id that is not a number is answered with a 400 before the handler runs. `/now` is a
coroutine: it finds `example.com` through DNS, fetches it over HTTP, and returns that
server's `Date` header. Its coroutine frame comes from the request's memory arena, not
from a heap.

The same file builds three ways:

| Build | What it is | Run it |
|---|---|---|
| `hello_web` (linux-gcc, linux-clang) | a Linux process on io_uring sockets | `tools/run.py hello-web --host linux --port 8080` |
| `hello_web.efi` (kvm-x86_64, qemu-aarch64) | a UEFI image with no OS, booted by QEMU | `tools/run.py hello-web --host uefi-x86_64 --port 8080` |
| `hello_web_sim` (hosted presets) | its simulated twin, a deterministic network in one process | `tools/check.py test hello_web_twin` |

A ctest test boots the image under QEMU. The image leases an address over DHCP and serves
each route. It fetches `/now` by name through the test's DNS server and upstream, and
answers 502 and 504 when the test stops them.
The twin test covers the same routes, and adds packet loss, reordering and failing
upstreams.

### What is in the image

`hello_web.efi` for x86-64 is **393,728 bytes**: 306,029 bytes of code, 27,280 of
read-only data and 5,632 of data. Its buffers and pools, which take no space in the
file, are 7.6 MB. Grouped by role, the code is:

| Part | Libraries | Code |
|---|---|---|
| Boot and platform | UEFI entry, x86-64 CPU and interrupts, ACPI, PCI | 20.9 KB |
| Network driver | virtio-net | 16.5 KB |
| TCP/IP | Ethernet, ARP, IPv4, UDP, ICMP, TCP | 82.6 KB |
| Network services | DHCPv4 client, DNS resolver | 36.7 KB |
| HTTP | HTTP/1.1 server and client, URI parsing | 66.2 KB |
| The web framework | routing, parameter binding, the fetcher, error pages | 26.5 KB |
| Runtime | cooperative executor, allocators and pools, buffers, entropy, clocks | 15.1 KB |
| Exceptions | the in-tree unwinder and C++ runtime, stack-trace capture | 28.5 KB |
| Other | formatting, compiler support | 8.4 KB |

These figures were measured on 2026-12-14, from the symbol table of the kvm-x86_64 build
(Clang 20). The image has no kernel and no POSIX layer. It runs no threads and has no
general-purpose heap. Multitasking is cooperative, written as C++ coroutines. C++ exceptions work in the image: the tree carries its own unwinder and C++
runtime for it.

Turning on HTTPS (`web::https`, the project's own TLS 1.3) or mDNS (`web::mdns("vtr")`)
is one more argument to `web::run`. An application that doesn't ask for a feature
carries none of its code: footprint gates in the build check this. HTTP/2 (`web::h2`)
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
             encoding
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
