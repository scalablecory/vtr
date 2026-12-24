# Patches from the Windows PC

Changes that the Windows PC's work (phase 13g) needs in components it was asked not to
edit. They are the Linux lead's to apply, from the repository's root with
`git apply plan/briefs/windows-pc-patches/NAME.patch`; each is deleted once it has landed,
and a test it makes needless leaves `windows_unported_tests` in `cmake/registry.json` in
the same commit.

- `hello-lab-options.patch` (tools batch 8, J3 in `plan/tools.md`): the tests' CMake lines
  in `examples/hello-web/` and `platforms/hyperv-x86_64/` pass `--rtc`, whose two older
  names (`--no-rtc`, `--now-before-lease`) then go from `hello_lab.py` with their test and
  mutants, and `examples/hello-web/README.md` describes the shared lab, `--keep-console`,
  `--rtc` and `--keep`. Nothing waits for it: until then the older names work and mean the
  same. After it: `python3 -m unittest tools/tests/test_hello_lab.py` (it reads the
  options from the CMake files), `tools/mutate.py --check-spec`, and
  `hello_web_qemu_no_rtc` and `hello_web_hyperv_dns4_qemu` on kvm-x86_64. Tick J3's
  sub-item.

The Linux lead applied the seven before it on 2026-12-23 (`pools`,
`upper-layers`, `web-arena`, `web-host-crypto`, `linux-nodelay`, `quic-ring-copy`,
`h3-send-ring`), after which 24 tests passed on linux-gcc (pools, http, the request
parser, web's arena, quic, http3, the https example, the web-app's Linux and simulated
builds, hello-web's twins and Linux host) and `hello_web_qemu` on kvm-x86_64.
`web-no-traces.patch` was dropped, as its entry advised.
