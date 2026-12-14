# vtr

A from-scratch C++23 ecosystem of independently shippable, coroutine-native systems libraries
(buffers, allocators, executor, async I/O, networking, TLS, HTTP, drivers) that can also be
composed into a self-contained application image that boots directly on a VM or on physical
hardware, with no guest operating system.

> **Status: preview.** Milestones M1 to M4 are declared: the M1 web application, hardened
> (M1c); multicore, the HTTP client, SNTP and standalone releases (M2); AArch64, native
> multicore and a Cortex-M33 constrained profile (M3); HTTPS on the project's own TLS 1.3
> (M4). Libraries on the M1 path are preview 0.4.0. No API is final, nothing is released
> or licensed yet, and no platform support is claimed beyond the tested ones. What is
> under way is in [PLAN.md](PLAN.md).

## The idea

- **Libraries first.** Every substantial component is a standalone product with its own API,
  tests, benchmarks and releases. The HTTP stack should be a competitive client/server library
  on Linux with io_uring for people who never touch bare metal.
- **The platform is a composition.** A bootable application is those same libraries linked
  with native adapters (boot, CPU, interrupts, DMA, drivers) instead of hosted ones. The
  platform does not own the libraries, and no library depends on the platform.
- **The application is the machine.** In a bootable image there is no kernel/userspace split,
  no process model, no POSIX layer and no preemptive application scheduler. Multitasking is
  cooperative, expressed with C++ coroutines.

```mermaid
flowchart TD
    A[Hosted applications] --> L[Independent libraries]
    B[Bootable applications] --> L
    L --> H[Hosted adapters: io_uring, IOCP]
    L --> N[Native adapters: VirtIO, VMBus, NICs, NVMe, boards]
    L --> S[Deterministic simulation]
```

## Governing principles

| Principle | In practice |
|---|---|
| Strict pay-for-use | An unselected feature costs no code, state, initialization or steady-state work. Verified by release gates, not assumed. |
| Ownership before synchronization | Core-local state, move-only handles and explicit transfer first; locks, atomics and lock-free structures only where measured. |
| Locality first | Cache layout, NUMA placement and queue-to-core ownership are design inputs, not late optimizations. |
| Completion-oriented I/O | The operation, not the caller's coroutine frame, owns in-flight buffers. Cancellation is not reclamation. |
| Zero-copy by design | Buffers pass across layers as leases and slices; copying is a deliberate, measured choice. |
| Bounded resources | Explicit limits and backpressure on tasks, queues, buffers, connections and streams. |
| Deterministic core logic | Protocol state machines are separated from clocks, devices, scheduling and allocation so they run under simulation. |
| Evidence-driven | Findings from existing projects become requirements, decisions and regression tests. |

Non-goals: a general-purpose OS, POSIX or Linux ABI compatibility, requiring the whole platform
to use one library, or permanent dependence on third-party implementations of core components.
Compilers, firmware, standards, test vectors and interoperability peers are not reimplemented.

## Targets

In rough order of arrival. Tested today: Linux (io_uring, and the native stack over a TAP
device) and the QEMU machines `q35` (x86-64 UEFI), `virt` (AArch64 UEFI and kernel
images), `raspi3b`, `raspi4b`, `xlnx-zcu102`, `mps2-an505` and riscv32 `virt`. None is supported
yet: no release claims a platform.

| Kind | Targets |
|---|---|
| Emulated | QEMU/KVM with VirtIO, x86-64 then AArch64. Part of the first milestone. |
| Hosted | Linux (io_uring), also part of the first milestone; Windows (IOCP) later |
| Other hypervisors and clouds | Hyper-V; AWS EC2 Nitro; Azure |
| Bare metal | x86-64 UEFI; AArch64; Raspberry Pi Zero 2 W, 3B, 4B, 5 |
| Microcontrollers | RP2350 (Cortex-M33 and Hazard3 RISC-V cores); ESP32 families |
| Simulation | Hosted deterministic simulation with virtual network and block devices |

## Repository layout

```text
cmake/        Shared CMake modules, toolchain files and presets support
libraries/    Portable, independently shippable libraries by area (core, io, net, platform,
              time, media, security, storage)
hal/          Hardware abstraction layer: OS, device and machine backends (linux, virtio, ...)
platforms/    Composition roots for bootable targets (boot, CPU, memory, interrupts)
examples/     Standalone hosted examples and bootable applications
tests/        Cross-library conformance, interoperability, simulation and integration tests
benchmarks/   Cross-library and end-to-end benchmark comparisons
research/     Standards register, compliance matrices, studies of other projects
design/       Architecture, requirements, threat model and decision records
hardware/     Board projects (KiCad, generated from Python): what a manufacturer needs
tools/        Image builder, test runner and other development tooling
```

Each directory has a README describing what belongs there. Per-library unit tests, benchmarks
and examples live inside the library; the top-level `tests/`, `benchmarks/` and `examples/`
hold only what spans libraries. The libraries are listed by area in
[libraries/README.md](libraries/README.md), the hardware backends in
[hal/README.md](hal/README.md).

## First milestone

M1 is one application that configures itself with DHCPv4, answers mDNS for its host name, and
serves an HTTP response containing a greeting and its uptime. The same source is built three
ways: as an image that boots on QEMU with no guest OS, using the project's own drivers and
TCP/IP stack; as an ordinary Linux process on io_uring sockets; and as a Linux process
running the native stack over a TAP device (the development vehicle for the no-OS path).
All three pass the automated acceptance test in [examples/web-app](examples/web-app/README.md).
Every I/O abstraction therefore has an OS and a no-OS implementation from the start, and most
development and testing happens on Linux. M1 is verified by automated tests and needs no physical hardware; nothing
in the plan before the final, open-ended hardware phases depends on owning a board.

## Building

CMake presets, one per profile:

```sh
cmake --preset linux-gcc  && cmake --build --preset linux-gcc  && ctest --preset linux-gcc
cmake --preset kvm-x86_64 && cmake --build --preset kvm-x86_64 && ctest --preset kvm-x86_64
cmake --preset qemu-aarch64 && cmake --build --preset qemu-aarch64 && ctest --preset qemu-aarch64
cmake --preset qemu-cortex-m && cmake --build --preset qemu-cortex-m && ctest --preset qemu-cortex-m
```

A hosted preset (`linux-gcc`, `linux-clang`, `linux-asan`, `linux-tsan`, `linux-fuzz`,
`linux-coverage`, `linux-fma`, and `linux-aarch64` under qemu-user)
produces ordinary executables and tests; `kvm-x86_64` produces bootable UEFI images and runs
them under QEMU/KVM (`kvm-x86_64-1core` the single-core profile, whose allocators have no
atomics), and `qemu-aarch64` does the same for AArch64 on QEMU's `virt` machine
(TCG, AAVMF). `qemu-cortex-m` builds the constrained profile, ELF images for a Cortex-M33
on QEMU's `mps2-an505` with no heap and no network, and `qemu-riscv32` the same profile
for the RP2350's Hazard3 RISC-V cores, on QEMU's riscv32 `virt` with their ISA.
Toolchains: GCC 14 and Clang 20 on Linux; Clang 20 for the UEFI images; an
`arm-none-eabi` GCC (devkitARM's 16.1 here) for Cortex-M and a `riscv-none-elf` GCC
(xPack's 15.2) for RV32 (see [design/decisions](design/decisions/README.md), 0038 and
0041). The language baseline is C++23;
C++26 facilities and C++ modules are not assumed.

Every preset compiles through ccache (the `base` preset's launcher: `base_dir` is the
checkout, so worktrees share hits, and `max_size=60G`). A ccache call without those
settings (`ccache -c`, another project) uses the user's `~/.config/ccache/ccache.conf`,
whose default limit of 5 GiB would clean the shared cache: that file should say
`max_size = 60G` too. The hosted presets link with LLD 20 (`CMAKE_LINKER_TYPE=LLD`, the
`hosted-lld` preset); `linux-gcc` adds `-B/usr/lib/llvm-20/bin/` so that GCC finds LLD
20's `ld.lld` and not the llvm-mos one on `PATH`. The debug presets are optimized for
test time: `linux-gcc` at `-Og`, `linux-asan` and `linux-tsan` at `-O1` with frame
pointers, `linux-coverage` at `-O0` so line counts stay exact; `linux-clang` is
`RelWithDebInfo` (`-O2 -g`). Testing has three tiers: `tools/ci.sh inner <component>` (one module, under 5 minutes), `tools/ci.sh outer` (under 20 minutes) and `tools/ci.sh last-line` (ASan, fuzzing and every preset, under 60 minutes).

## Documentation

- [PLAN.md](PLAN.md): roadmap index (status, ordering, milestones); phase work items,
  exit criteria, milestone definitions and open decisions in [plan/](plan/).
- [ARCHITECTURE.md](ARCHITECTURE.md): the concepts the code is built on, the layers and
  the build shapes, in two screens.
- [design/](design/README.md): architecture, principles, requirements, threat model and
  decision records.
- [research/](research/README.md): the standards register, the compliance matrices and
  studies of other projects.

## License

Not yet chosen. Until a license is added, no rights are granted to use, modify or
redistribute this work.
