# Patches from the Windows PC

Changes that the Windows PC's work (phase 13g) needs in components it was asked not to
edit. They are the Linux lead's to apply, from the repository's root with
`git apply plan/briefs/windows-pc-patches/NAME.patch`; each is deleted once it has landed,
and a test it makes needless leaves `windows_unported_tests` in `cmake/registry.json` in
the same commit.

Waiting:

- `quic-32-bit.patch`, urgent: main at 5af52958e does not compile for 32-bit targets, by
  a fault of `quic-ring-copy.patch`. `std::min` gets a `size_t` and an `unsigned long`,
  which are two types there. Three lines of `libraries/net/quic/src/buffers.cpp`. With it
  `freestanding_link_probe` builds on qemu-cortex-m and qemu-riscv32, and
  `quic_connection_test` and `hello_web_h3_twin` pass on linux-gcc.
- `windows-crypto.patch`: at a0f8be3cd `crypto_aead_fuzz` and `tls_bench` do not link for
  Windows (`__builtin_cpu_supports` needs the compiler's runtime library, which a Windows
  program does not link), so `tools/ci.sh build-test windows-clang` stops at its build.
  Past that, one test of the 361 fails there, `tls_bench_smoke`, for want of its program;
  with the patch, which reads CPUID, it passes. The patch also puts `crypto` in the
  registry's Windows list, less the valgrind check: its 23 tests pass there.
  `crypto_aead_fuzz_replay`, `crypto_bench_smoke` and `tls_bench_smoke` pass with it on
  linux-gcc and linux-clang, and with it and `quic-32-bit.patch` `freestanding_link_probe`
  builds on qemu-cortex-m and qemu-riscv32. Made anew on 2026-12-23, when `x509` and the
  network stack joined the registry's list on the branch `windows`: it applies after that
  branch's merge (`hyperv` has it), and to nothing before it.
- `ntp-rate-kiss.patch`, not urgent; made anew on 2026-12-23 for the second change to the
  first burst (`speed` at f1eaa7cbc, which `hyperv` has), and applies only after its
  merge. After a RATE kiss the full NTP client still sends the one
  request that was already due, 2 s later in a burst. RFC 5905 7.4: "For kiss code RATE,
  the client MUST immediately reduce its polling interval to that server". With the patch
  that request waits for the longer poll: one line of `libraries/net/ntp`, its test and
  mutant, its README and CHANGELOG, and `rfc5905.md` row 5 from partial to met.
  hello-web's twin expects the extra request, so the patch also changes one expected value
  and two comments in `examples/hello-web/sim/`. With it the four ntp tests and both
  hello-web twins pass on linux-gcc and linux-clang, and hello-web's other six simulated
  tests and `m1_sim` on linux-gcc; the new mutant is killed, and the four of hello-web's
  that are on ntp's files; with `quic-32-bit.patch` too, `freestanding_link_probe` builds
  on qemu-cortex-m and qemu-riscv32. On applying it, tick the RATE sub-item of
  `plan/phase-13-precision-time.md`.

The Linux lead applied the last seven on 2026-12-23 (`pools`, `upper-layers`, `web-arena`,
`web-host-crypto`, `linux-nodelay`, `quic-ring-copy`, `h3-send-ring`), after which 24
tests passed on linux-gcc (pools, http, the request parser, web's arena, quic, http3, the
https example, the web-app's Linux and simulated builds, hello-web's twins and Linux host)
and `hello_web_qemu` on kvm-x86_64. `web-no-traces.patch` was dropped, as its entry
advised.
