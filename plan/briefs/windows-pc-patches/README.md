# Patches from the Windows PC

Changes that the Windows PC's work (phase 13g) needs in components it was asked not to
edit. They are the Linux lead's to apply, from the repository's root with
`git apply plan/briefs/windows-pc-patches/NAME.patch`; delete each once it has landed.

From "Windows I/O backends"; all three passed `git apply --check` on main at 14dfb5a9f
(2026-12-23):

- `web-includes.patch`: main's `web_version_refused_0` to `_2` fail on every preset since
  `hpack.hpp` includes `field-coding`, which `web`'s hand-written include list lacks. With
  it, all three cases do as they should (compiled by hand with GCC 14; not run in ctest).
- `pools.patch`: `pools_test.cpp` without `fork`. Then `pools` can join the `windows` list
  in `cmake/registry.json`: its three test programs, 45 cases, passed on Windows.
- `upper-layers.patch`: `vtr/dns/detail/race.hpp`, `libraries/net/quic/examples/hq.cpp`
  and three test files without `fork` or `dirent.h`. In a scratch tree on Windows, dhcp's
  53 cases passed, http's 55 and 14, and dns's 14 and 23. These entries of
  `windows_unported_tests` in `cmake/registry.json` go with it: `dhcp_test`, `http_test`,
  `http_request_parser_test`, `dns_connect_test` and `dns_connect_dual_test`.
  `dns_connect_trace_test` stays: it also reads libstdc++'s `exception_ptr`.

From the search for what limits hello-web's large answers; both passed `git apply --check`
on the files of main at 397aa2bd4 (2026-12-23), alone and with the other applied:

- `web-host-crypto.patch`: every web host's TLS and QUIC use the CPU's AES instructions
  (below).
- `linux-nodelay.patch`: the Linux process's HTTP and HTTPS listeners without Nagle's
  algorithm (below).

## upper-layers.patch

What to look at before it lands: none of it ran on Linux. The
children had `alarm(20)`, and `holds_in_child` has no time limit, so a client that spins
now fails at ctest's timeout; the comments that name the alarm need the same change. In
`race.hpp` the `static_assert` now checks the offset inside the new base `linked`, and no
longer that this base is first in the promise.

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

HTTP/3 has another limit, which was not looked for. After the change the Linux process
waits for most of the time; `linux-nodelay.patch` is about that.

`hello_web` on kvm-x86_64: +256 of `.text` (1,294,682 to 1,294,938), nothing in the other
sections. The showcase's image sizes need `tools/readme_image.py measure`.

It passed: `ci.sh deps`; on linux-clang and linux-gcc the hello-web twins,
`hello_web_linux`, two footprint gates, `m1_sim_https`, the web app's HTTPS over sockets
and TAP, and the `https` example with its twin and interop test; `hello_web_qemu` and
`m1_uefi_https` on kvm-x86_64; `m1_uefi_https` on qemu-aarch64. Not run: the 32-bit
presets, `linux-asan`, and an AArch64 Linux process. No test fails when the features are
left out: only the change below would make that an error.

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
is killed. No test fails without it. Other users of `io::no_delay` on `uring` have the
same stall: `examples/https`, `examples/reverse-proxy` and `examples/multicore-http`. A
`set_nodelay` on `uring`'s streams would cover them all, for a system call per connection.
