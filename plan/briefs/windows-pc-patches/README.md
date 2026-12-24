# Patches from the Windows PC

Changes that the Windows PC's work (phase 13g) needs in components it was asked not to
edit. They are the Linux lead's to apply, from the repository's root with
`git apply plan/briefs/windows-pc-patches/NAME.patch`; each is deleted once it has landed,
and a test it makes needless leaves `windows_unported_tests` in `cmake/registry.json` in
the same commit.

Waiting:

- `windows-crypto.patch`: at 5af52958e `crypto_aead_fuzz` and `tls_bench` do not link for
  Windows, so `tools/ci.sh build-test windows-clang` stops at its build.
  `__builtin_cpu_supports` needs the compiler's runtime library, which a Windows program
  does not link; the patch reads CPUID. It also puts `crypto` in the registry's Windows
  list, less the valgrind check, so its tests run there. With it all 23 of them and
  `tls_bench_smoke` pass on Windows, and `crypto_aead_fuzz_replay`, `crypto_bench_smoke`
  and `tls_bench_smoke` on linux-gcc and linux-clang.

The Linux lead applied the seven before it on 2026-12-23 (`pools`,
`upper-layers`, `web-arena`, `web-host-crypto`, `linux-nodelay`, `quic-ring-copy`,
`h3-send-ring`), after which 24 tests passed on linux-gcc (pools, http, the request
parser, web's arena, quic, http3, the https example, the web-app's Linux and simulated
builds, hello-web's twins and Linux host) and `hello_web_qemu` on kvm-x86_64.
`web-no-traces.patch` was dropped, as its entry advised.
