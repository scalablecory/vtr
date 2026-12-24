# Patches from the Windows PC

Changes that the Windows PC's work (phase 13g) needs in components it was asked not to
edit. They are the Linux lead's to apply, from the repository's root with
`git apply plan/briefs/windows-pc-patches/NAME.patch`; each is deleted once it has landed,
and a test it makes needless leaves `windows_unported_tests` in `cmake/registry.json` in
the same commit.

Waiting:

- `ntp-rate-kiss.patch`, not urgent; made anew on 2026-12-23 for the second change to the
  first burst (a burst with one to three answers), and applies only after its merge. After
  a RATE kiss the full NTP client still sends the one request that was already due, 2 s
  later in a burst. RFC 5905 7.4: "For kiss code RATE, the client MUST immediately reduce
  its polling interval to that server". With the patch that request waits for the longer
  poll: one line of `libraries/net/ntp`, its test and mutant, its README and CHANGELOG,
  and `rfc5905.md` row 5 from partial to met. hello-web's twin expects the extra request,
  so the patch also changes one expected value and two comments in
  `examples/hello-web/sim/`. With it the four ntp tests and both hello-web twins pass on
  linux-gcc and linux-clang, and hello-web's other six simulated tests and `m1_sim` on
  linux-gcc; the new mutant is killed, and the four of hello-web's that are on ntp's
  files; with `quic-32-bit.patch` too, `freestanding_link_probe` builds on qemu-cortex-m
  and qemu-riscv32. On applying it, tick the RATE sub-item of
  `plan/phase-13-precision-time.md`.

The Linux lead applied the last seven on 2026-12-23 (`pools`, `upper-layers`, `web-arena`,
`web-host-crypto`, `linux-nodelay`, `quic-ring-copy`, `h3-send-ring`), after which 24
tests passed on linux-gcc (pools, http, the request parser, web's arena, quic, http3, the
https example, the web-app's Linux and simulated builds, hello-web's twins and Linux host)
and `hello_web_qemu` on kvm-x86_64. `web-no-traces.patch` was dropped, as its entry
advised.
