# Patches from the Windows PC

Changes that the Windows PC's work (phase 13g) needs in components it was asked not to
edit. They are the Linux lead's to apply, from the repository's root with
`git apply plan/briefs/windows-pc-patches/NAME.patch`; each is deleted once it has landed,
and a test it makes needless leaves `windows_unported_tests` in `cmake/registry.json` in
the same commit.

Waiting:

- `windows-crypto.patch`: at a0f8be3cd `crypto_aead_fuzz` and `tls_bench` do not link for
  Windows (`__builtin_cpu_supports` needs the compiler's runtime library, which a Windows
  program does not link), so `tools/ci.sh build-test windows-clang` stops at its build.
  Past that, one test of the 361 fails there, `tls_bench_smoke`, for want of its program;
  with the patch, which reads CPUID, it passes. The patch also puts `crypto` in the
  registry's Windows list, less the valgrind check: its 23 tests pass there.
  `crypto_aead_fuzz_replay`, `crypto_bench_smoke` and `tls_bench_smoke` pass with it on
  linux-gcc and linux-clang, and with it and `quic-32-bit.patch` (branch `hyperv`)
  `freestanding_link_probe` builds on qemu-cortex-m and qemu-riscv32. Made anew on
  2026-12-23, when `x509` and the network stack joined the registry's list on the branch
  `windows`: it applies after that branch's merge, and to nothing before it.

The Linux lead applied the seven before it on 2026-12-23 (`pools`,
`upper-layers`, `web-arena`, `web-host-crypto`, `linux-nodelay`, `quic-ring-copy`,
`h3-send-ring`), after which 24 tests passed on linux-gcc (pools, http, the request
parser, web's arena, quic, http3, the https example, the web-app's Linux and simulated
builds, hello-web's twins and Linux host) and `hello_web_qemu` on kvm-x86_64.
`web-no-traces.patch` was dropped, as its entry advised.
