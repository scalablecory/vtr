# vtr

vtr is a set of C++23 libraries written from scratch: TCP/IP, TLS 1.3 and HTTP/3, file
systems, device drivers, timekeeping, color and sound. Each is made to work alone in
another program. Together they also make programs that boot with no operating system.

**[See what it does](https://scalablecory.github.io/vtr/)**: a C++ file that boots as a
web server, a theme made from one color, and a bass boost to hear on a song.

> **This is an experiment.** vtr gives AI agents a hugely complex code base and has them
> organize their own work on it, for long stretches with nobody watching. The goal is to
> discover the process that gets them to code that an expert would find useful, thorough
> and correct, with as little human steering as possible and no human code review.
>
> This code is full of bugs, and the quality varies from one part to the next. An
> experienced systems engineer guided some of the design, but no human has reviewed the
> code. It isn't meant for professional projects, and it doesn't promise to be fit for them.
> Please don't use it as if it did. It has [no license](#license) yet.

## What is in it

[libraries/README.md](libraries/README.md) lists every library. By area:

- [Networking](libraries/net/README.md): Ethernet, TCP/IP, DHCP, DNS, mDNS, NTP, QUIC,
  HTTP/1.1 to HTTP/3, and a web framework on top.
- [Security](libraries/security/README.md): cryptography, certificates and TLS 1.3.
- [Storage](libraries/storage/README.md): partitions, FAT and exFAT, SD cards and flash.
- [Formats](libraries/formats/README.md): JSON.
- [Media](libraries/media/README.md): color and themes, text on a screen, filters and
  effects for sound.
- [Time](libraries/time/README.md): measuring clocks and steering them.
- [Core](libraries/core/README.md): memory, buffers, coroutines and numbers.
- [I/O](libraries/io/README.md): what a stream, a datagram socket and a disk have in
  common everywhere, the executor that runs the code waiting on them, and a simulator for
  tests.
- [Platform](libraries/platform/README.md): how firmware and buses describe a machine, and
  USB.
- [Systems and devices](hal/README.md): io_uring, Windows, Hyper-V, processors, network
  cards and disks.

Only the last of these names an operating system or a device. A program chooses its parts
from there when it is compiled, so the same web server is a Linux process, an image that
boots, and a simulated machine whose network loses packets in the tests.
[ARCHITECTURE.md](ARCHITECTURE.md) explains how that works.

## Use one library

vtr has no license yet, so no rights are granted to use, modify or redistribute it. This is
how a program takes a library, for the day when it has one.

Put a copy of this repository, or a link to it, in your project as `vtr`, and name the
library in your `CMakeLists.txt`:

<!-- example: tests/consumer/first/CMakeLists.txt -->
```cmake
cmake_minimum_required(VERSION 3.28)
project(settings LANGUAGES CXX)

include(vtr/cmake/vtr.cmake) # vtr is a copy of the repository
vtr_require(json)

add_executable(settings settings.cpp)
target_link_libraries(settings PRIVATE vtr::json)
```

This is `settings.cpp`:

<!-- example: tests/consumer/first/settings.cpp -->
```cpp
// Reads a server's settings from JSON, and says what is wrong with those it cannot use.
#include <cstdint>
#include <print>
#include <string>
#include <string_view>
#include <vtr/json/json.hpp>

namespace json = vtr::json;

struct settings {
  std::string host;
  std::uint16_t port = 0;
  static constexpr auto json = json::members();
};

void start(std::string_view text) {
  if (const auto wanted = json::read<settings>(text))
    std::println("{}, port {}", wanted->host, wanted->port);
  else
    std::println("settings:{}", json::explain(text, wanted.error()));
}

int main() {
  start(R"({"host": "example.org", "port": 8080})");
  start(R"({"host": "example.org", "port": 80800})");
}
```

Build it and run it:

```sh
cmake -B build -DCMAKE_CXX_COMPILER=g++-14
cmake --build build
./build/settings
```

<!-- output: tests/consumer/first/settings.out -->
```text
example.org, port 8080
settings:1:33: number out of range (/port)
  {"host": "example.org", "port": 80800}
                                  ^
```

You need Linux, GCC 14 or Clang 20, CMake 3.28 and Python 3.
[In your own program](libraries/USAGE.md#in-your-own-program) has the other ways, Windows
among them. The [usage guides](libraries/USAGE.md) show the libraries in real programs,
[JSON](libraries/formats/json/USAGE.md) too, and say how finished each one is.

## Build and test vtr

You need GCC 14, Clang 20 with its `lld`, `llvm` and `clang-format`, Ninja, ccache, Python
3 and CMake 4.5 (Ubuntu 24.04's 3.28 is too old here).
[`tools/ci/setup-github.sh`](tools/ci/setup-github.sh) installs the Ubuntu packages on a
build server and names them all.

```sh
tools/ci.sh inner json                    # build a library and run all its tests
tools/check.py test json_reader_test      # build and run one test
```

## Boot a program without an operating system

[hello-web](examples/hello-web/README.md) is a web server in one C++ file. On an x86-64
Linux machine with KVM, this builds its image and boots it in a virtual machine:

```sh
tools/qemu/build-qemu.sh     # once: builds QEMU into ~/.local/opt
tools/run.py hello-web --host uefi-x86_64 --port 8080
curl localhost:8080          # in another terminal
```

It answers `Hello from vtr!`, and shows a dashboard to a browser. Its screen and the
dashboard show each operation as it runs, and what it waits on: "offer, 3.2 s left".
Beyond the tools above
it needs OVMF, `mtools` and `dosfstools`; the first script names at its top what QEMU is
built with. [The walk-through](showcases/hello-web.md) explains the program part by part.

## Before you change something

- [CLAUDE.md](CLAUDE.md): the rules that a change follows, for agents and people.
- [INTENT.md](INTENT.md): what the project is meant to be.
- [cmake/README.md](cmake/README.md#the-presets-cmakepresetsjson): the presets for other
  compilers, systems and boards.
- [tools/README.md](tools/README.md): every tool.
- [design/decisions/](design/decisions/README.md): why things are as they are.
- [research/](research/README.md): the standards, and how far each one is met.

## Where it stands

The tests run on Linux, some libraries' on Windows too. Images boot in QEMU, for x86-64,
AArch64, Cortex-M33 and RISC-V, and on Hyper-V. None has run on a physical board yet:
[board support](platforms/support/README.md) says for each board what is emulated, what is
only modeled and what is not started. No API is final, and nothing has been released.
[PLAN.md](PLAN.md) has what is done and what comes next.

## License

Not yet chosen. Until a license is added, no rights are granted to use, modify or
redistribute this work.
