# Patches from the Windows PC

Changes that the Windows PC's work (phase 13g) needs in components it was asked not to
edit. They are the Linux lead's to apply, from the repository's root with
`git apply plan/briefs/windows-pc-patches/NAME.patch`; delete each once it has landed.

Apply them in this order. All eight applied so, one after the other, to the `windows` branch
with `hyperv` merged (2026-12-23). Each applies alone too, but for the last, which needs
`quic-ring-copy.patch`, and for `upper-layers.patch`, whose `holds_in_child` with a time
limit comes with the `windows` branch.

- `web-includes.patch`: main's `web_version_refused_0` to `_2` fail on every preset since
  `hpack.hpp` includes `field-coding`, which `web`'s hand-written include list lacks. With
  it all three pass.
- `pools.patch`: `pools_test.cpp` without `fork`. Its entry: `pools_test`.
- `upper-layers.patch`: `http_test.cpp` without `fork`, `http_request_parser_test.cpp`
  without `dirent.h`, and one line of `libraries/net/quic/examples/hq.cpp`, which took an
  iterator for a pointer. Their entries: `http_test`, `http_request_parser_test`.
- `web-arena.patch`: `web_arena_test.cpp` without `std::aligned_alloc`, which Microsoft's
  library lacks. Its entry: `web_arena_test`.
- `web-host-crypto.patch`: every web host's TLS and QUIC use the CPU's AES instructions.
- `linux-nodelay.patch`: the Linux process's HTTP and HTTPS listeners without Nagle's
  algorithm.
- `quic-ring-copy.patch`: QUIC's rings copied in at most two pieces, not byte by byte.
- `h3-send-ring.patch`: HTTP/3 answers three times as fast, for more memory.
- `web-no-traces.patch`, added after those eight and independent of them: the error page
  says "trace: none (not kept on this system)" on Windows, where it said "never thrown,
  or its record overwritten". It needs the `windows` branch. No other system's page or
  image changes. `windows_error_page_test` checks it.

An "entry" is one of `windows_unported_tests` in `cmake/registry.json`, which goes in the
same commit as the patch that makes it needless. With the first four applied, the tests
they name passed on `windows-clang`, `linux-gcc` and `linux-clang`, `web_arena_test` on
`linux-asan` too; `hq.cpp` was not built that time. The last four come from the search for
what limits hello-web's large answers and are described below; `ci.sh deps` passed with
them applied.

## web-host-crypto.patch

Decision 0045 (item 9) has the platform tell the crypto library what the CPU can do. No
composition did, so all of them ran the portable AES-GCM.

The patch adds `vtr/web_host/crypto_features.hpp`, whose `cpu_crypto_features()` asks
`x86_64::crypto_features()` or `aarch64::crypto_features()`. `https_server` and
`h3_service` take it themselves, so no host can leave it out: the UEFI images, Hyper-V,
the Linux process, the web app's builds and the twins. No new source is needed for Linux:
CPUID can be read by a process, and the kernel emulates the read of AArch64's ID register.
The hosted builds link `x86_64` or `aarch64` for the header. The only TLS client and
ticket keys in a composition are those of `examples/https`, which it changes too.
`libraries/net/quic/examples/hq.cpp` and the examples of `tls` and `tls-stream` still run
portable: a library's example cannot include a platform's header.

Large answers (4 MiB each), MB/s, one boot or process each, three runs, load average 2 to
10:

| | Before | After |
|---|---|---|
| KVM, HTTPS/1.1 | 21, 21, 21 | 157, 157, 157 |
| KVM, HTTP/2 | 21, 21, 21 | 156, 154, 156 |
| KVM, HTTP/3 | 3.9 | 4.0 |
| Hyper-V, HTTPS/1.1 (two runs) | 21, 21 | 142, 144 |
| Linux process, HTTPS/1.1 | 18, 18, 18 | 92, 91, 81 |
| Linux process, HTTP/2 | 18, 18, 18 | 86, 87, 89 |
| Linux process, HTTP/3 | 4.0 | 4.2 |

HTTP/3 has another limit (`h3-send-ring.patch`). After the change the Linux process
waits for most of the time; `linux-nodelay.patch` is about that.

`hello_web` on kvm-x86_64: +256 of `.text` (1,294,682 to 1,294,938), nothing in the other
sections. The showcase's image sizes need `tools/readme_image.py measure`.

It passed: `ci.sh deps`; on linux-clang and linux-gcc the hello-web twins,
`hello_web_linux`, two footprint gates, `m1_sim_https`, the web app's HTTPS over sockets
and TAP, and the `https` example with its twin and interop test; `hello_web_qemu` and
`m1_uefi_https` on kvm-x86_64; `m1_uefi_https` on qemu-aarch64. Not run: the 32-bit
presets, `linux-asan`, and an AArch64 Linux process.

A new gauge, `https.aes_instructions` in `/stats`, says whether TLS runs on the CPU's
instructions. `m1_linux_sockets_https` compares it with `/proc/cpuinfo`, and its new mutation
entry (the features left out) is killed. The gauge was added after the runs above: since
then only that test ran, on linux-clang and linux-gcc. **Asked of the Linux lead:** nothing
tests that `h3_service` gives QUIC the features, nor that an image does; the first change
below would make leaving them out an error everywhere.

Two more changes, not built:

- **No silent default.** `cpu` is `{}` in `tls::server_config`, `tls::client_config` and
  `quic::config`, and a default argument of `ticket_keys`, `aes_gcm` and QUIC's key
  functions. Removing the initializer is not enough: an aggregate's member that is left
  out is still value-initialized. `cpu_features` has to lose its default constructor, as
  `clock_ref` has none, and gain a name for the portable choice, such as
  `cpu_features::portable()`. The callers then name one or the other: by grep about 37
  lines that make a TLS config, 21 that make a QUIC one and 17 `ticket_keys`, nearly all
  in tests and examples. It adds no code to an image.
- **The suite when the CPU has no AES.** The server takes the first suite of its
  provider's list that the client offers (`server_impl.hpp`, `on_client_hello`) and does
  not look at `cpu`; `default_suites` starts with AES-128-GCM. Without AES instructions it
  should take ChaCha20-Poly1305 when the client offers it: sealing 16 KiB on this PC, 456
  MB/s against 22.8. It matters for boards such as the Raspberry Pi 3 and 4, whose CPUs
  have no AES instructions, and not for a build whose target guarantees them.

## linux-nodelay.patch

`io::no_delay` sets the option on a stream that has `set_nodelay`, and does nothing on one
that has not. `uring`'s streams have not, so on the Linux process Nagle's algorithm stays
on and an answer's last segment waits for the client's delayed ACK, up to 48 ms. (The
comment in `uring/net.hpp` that "the kernel does not hold our bytes" is wrong for this
reason.)

The patch gives the option to the listeners of the web host and of the web app's sockets
build, whose streams inherit it. Plain HTTP over loopback, 4 MiB each on one connection:
97 to 155 MB/s before, 469 to 488 after. The process was on the CPU for 9 to 14% of the
time, and is for 98%. With both patches and TLS records of 16 KiB, HTTPS/1.1 gave 471 to
492 MB/s.

It has a cost: the writes are no longer gathered, so an answer that did not stall takes
longer. One 4 MiB answer on a new connection: 4.3 ms in the median and 48.5 at worst
before, 7.8 and 9.7 after. Larger response buffers would win that back. Tried and refused:
`MSG_MORE` on writes without `flush` delays small answers by 200 ms, because http does not
end an answer with `flush`.

It passed `hello_web_linux`, `m1_linux_sockets` and `m1_linux_sockets_https` on
linux-clang and linux-gcc; the mutation entry whose line it moves is changed with it and
is killed. The tests read `TCP_NODELAY` of the process's listening sockets
(a new helper beside `tools/netns/netns.py`, through `pidfd_getfd`), and an entry for each of the two
listeners is killed.

**Asked of the Linux lead:** `io::no_delay` still does nothing, without a word, on a stream
that has no `set_nodelay`, and no test says so. Other users of it on `uring` have the same
stall: `examples/https`, `examples/reverse-proxy` and `examples/multicore-http`. A
`set_nodelay` on `uring`'s streams would cover them all, for a system call per connection.

## quic-ring-copy.patch

`send_buffer` and `recv_buffer` copied a byte at a time, with a division for each to find its
place in the ring: with the CPU's AES in use, 60% of the instructions of the Linux process
during large HTTP/3 answers (callgrind). They now copy in one piece, or two where the ring
wraps. The process's CPU time for the same answers, of 8 KiB rings: 210 to 310 ms before,
160 to 230 after.

It passed, with the next patch and the two above applied: QUIC's test programs, its interop
with aioquic and its footprint test, HTTP/3's test programs, `hello_web_h3_twin` and
`hello_web_linux` on linux-clang and linux-gcc; three of QUIC's on `linux-asan`;
`hello_web_qemu` on kvm-x86_64; lint and release of `quic`. Its two mutation entries are
killed. Not run: `quic`'s whole gate, the 32-bit presets, and fuzzing beyond the replay.

## h3-send-ring.patch

Why HTTP/3 gives 4 MB/s on every host: a stream has at most its send ring on its way, 8 KiB
in `h3_storage`, and the next 8 KiB wait for the client's ACK, which clients delay (aioquic
by 1 ms, 2 with its timer; RFC 9000's default maximum is 25). Every round carried 8.0 KiB,
whatever the delay. Neither the congestion window, the cipher, datagrams sent singly nor the
client's flow control sets this rate.

The patch gives `connection_storage` a send ring of its own size, and `h3_storage` one of 32
KiB; the receive ring stays 8 KiB. 4 MiB answers to aioquic, MB/s, one run each, load average
1.8 to 2.6, `web-host-crypto.patch` in all:

| Client's ACK delay | 1 ms | 3 ms | 8 ms |
|---|---|---|---|
| Linux process, 8 KiB | 4.2 | 2.0 | 0.9 |
| Linux process, 32 KiB | 13.6 | 9.1 | 3.8 |
| Linux process, 64 KiB | 13.9 | 14.5 | 7.4 |
| KVM, 8 KiB | 4.0 | 2.0 | |
| KVM, 32 KiB | 13.9 | 8.6 | |

At 13.6 to 14.5 the client, which is Python, is on the CPU for all of the time, so the
server's own limit is not known. HTTP/3 was not measured on Hyper-V.

**It costs memory, for the Linux lead to weigh:** each of a connection's 16 streams has a
ring, so `hello_web`'s four connections take 2,970 KiB, not 1,434 (its `limits:` line). They
are taken in one block while HTTP/3 is served, idle or not. Rings lent to the streams that
have something to send would cost less, and are a larger change.

It passed what `quic-ring-copy.patch` lists. The new case of `quic_connection_test` checks
that the send ring alone bounds what is on its way, and its mutation entry is killed. No test
fails when `h3_storage` goes back to 8 KiB.
