# Architecture

What the code is built from and how the parts fit. The rules that protect this structure
are the invariants in [CLAUDE.md](CLAUDE.md#invariants), each with what checks it; this
file explains them and does not restate them. Decision records
([design/decisions/](design/decisions/README.md)) say why, and override
[design/architecture.md](design/architecture.md), the long draft this summarizes.

## The concepts everything is built on

1. **Lease** (`vtr::lease`, `buffer`, decision 0012). Exclusive ownership of one
   buffer, with an active region, headroom and tailroom. Destroying it returns the
   storage to its owner (a `buffer_pool`, an allocator). Bytes cross layers as leases
   and as slices shared from them, not as copies.
2. **Operation** (`io::op_table`, `async-io`, decisions 0011 and 0119). Lease-owning
   requests retain buffers in backend slots until terminal completion, even after an
   awaiting coroutine is gone. Borrowed-write awaiters instead require caller-kept
   immutable bytes through terminal completion and must not be abandoned while pending.
   Cancellation is not reclamation. Index/generation guards reject stale completions.
   Source waiting and independent receive parts remain open implementation obligations.
3. **Task and executor** (`vtr::task`, `coro`; `exec::executor`, `executor`; decisions
   0013, 0016, 0093). A task is a lazy coroutine whose frame comes from an allocator the
   caller names. One executor per core runs ready tasks and timers and does no I/O.
   `exec::run` drives it together with the I/O sources (an io_uring ring, a platform's
   interrupt source, the simulator's world) and idles in the one source that blocks.
4. **The I/O concepts** (`vtr/io/concepts.hpp`; `time::clock`). `byte_stream`,
   `stream_listener`, `datagram_socket`, `packet_device` and `block_device`. Each has a
   contract suite under `vtr/io/testing/`, and the Linux, no-OS and simulated
   implementations all pass it. Protocol code is a template over these concepts and never
   names a backend.
5. **Sans-I/O cores**. A protocol's decisions are plain functions over state, with time
   passed in: they take bytes and return what to send, and never await (`tcp`, `tls`,
   `quic`, `http2`, `ntp`'s engine, `http`'s parsers). A driver around the core does the
   I/O, the timers and the coroutines, over the concepts of point 4, so one protocol
   source runs on io_uring, on the native stack and in the simulator. `dhcp`, `dhcp6`,
   `dns` and `mdns` predate the split: their state machines are coroutines.
6. **Composition root**. One entry file names every concrete type: the platform, the
   drivers, the pools and their sizes, the stack's limits and the entropy source. It is
   in `examples/<app>/` or `platforms/<board>/`. Selection is static (templates and
   concepts), so what a composition does not name is not linked; footprint gates check
   that.

The machine services a driver needs (`dma_domain`, `mmio_mapper`, `interrupt_lines`,
`console`) are concepts too (`machine`, decisions 0025 and 0039). Drivers in `hal/` are
templates over them and over typed registers (`regs`), so a driver's host test runs it
against a register model.

## Layers

Each layer depends only on the layers below it. `tools/check-deps/rules.json` is the
checked form.

```text
examples/<app>/, platforms/<board>/  composition roots: name every type; main or app_main
hal/                                 backends that implement the concepts: linux/uring,
                                     virtio, e1000, x86_64, aarch64, bcm2835, ...
libraries/net, security, storage,    protocols, formats and algorithms, written as
  time, media, platform              templates over the concepts
libraries/io (async-io, executor)    the I/O concepts and the scheduler
libraries/core                       core, buffer, pools, allocators, coro, time, ...
```

A library area (`libraries/<area>/`) is a topic, not a layer: `core/sync` depends on
`io/executor`. The areas, and the names that differ between directory, target, include
path and namespace, are in [libraries/README.md](libraries/README.md). The backends, and
which component drives which device, are in [hal/README.md](hal/README.md).

## Build shapes

One source builds in three shapes.

| Shape | Presets | What runs | Below the concepts |
|---|---|---|---|
| Hosted | `linux-*` | a Linux process, and every unit test | `hal/linux`: io_uring sockets and TAP, `getrandom`, `mmap` |
| Freestanding image | `kvm-x86_64`, `qemu-aarch64`, `qemu-aarch64-kernel`; the constrained profile: `qemu-cortex-m`, `qemu-riscv32` | a UEFI image, an arm64 kernel Image or a microcontroller ELF, booted on QEMU by [qemu_run.py](tools/test-runner/README.md) | a platform (`platforms/<p>`) and the `hal/` drivers it names |
| Simulated twin | the hosted presets | a ctest binary with fixed seeds and link faults | `simulation`: virtual time, simulated devices, the drivers' register models |

The constrained profile has no heap and no network. Which components each freestanding
profile builds is `freestanding` in [cmake/registry.json](cmake/registry.json); the
build helpers are in [cmake/README.md](cmake/README.md). The M1 web app is the example
built in every shape: its builds are the table in
[examples/web-app/README.md](examples/web-app/README.md#builds).

## What is absent

- No component outside `hal/`, `platforms/` and `tools/` includes an OS or hardware
  header or uses inline assembly.
- No error mechanism of a library's own choosing. Exceptions and RTTI are on in every
  build (decision 0096): a failure throws one of `vtr/core/failure.hpp`'s kinds, while
  outcomes, input a peer sends at line rate, a full queue or configured limit and
  cancellation stay values. Memory running out is a crash (decision 0295). A no-OS image links the in-tree runtime
  (`libraries/core/unwind`, `libraries/core/cxxabi`); a hosted program the toolchain's.
  A library written before the kinds landed returns its failures as `std::expected`
  until 13j's E9 converts it.
- No general-purpose heap behind the libraries' backs. Frames, buffers and tables come
  from pools and allocators that the composition chooses. The general heap (`gheap`,
  being built; decision 0205) is for sizes and lifetimes that are irregular or rare; no
  profile requires it, and an image that does not use it links none of it.
- No threads and no preemption. Each core runs one executor cooperatively, and cores
  pass work to each other through explicit rings with doorbells (decisions 0029, 0037).
- No POSIX layer, no kernel and user split, no processes. In an image, the application
  is the machine.
- No runtime selection of backends: no factory and no driver registry. A backend is a
  type that the composition names.
- No third-party code in the runtime, the networking or the protocol cores.
