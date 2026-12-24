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

The Linux lead applied the seven before it on 2026-12-23 (`pools`,
`upper-layers`, `web-arena`, `web-host-crypto`, `linux-nodelay`, `quic-ring-copy`,
`h3-send-ring`), after which 24 tests passed on linux-gcc (pools, http, the request
parser, web's arena, quic, http3, the https example, the web-app's Linux and simulated
builds, hello-web's twins and Linux host) and `hello_web_qemu` on kvm-x86_64.
`web-no-traces.patch` was dropped, as its entry advised.
