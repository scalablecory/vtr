# Patches from the Windows PC

Changes that the Windows PC's work (phase 13g) needs in components it was asked not to
edit. They are the Linux lead's to apply, from the repository's root with
`git apply plan/briefs/windows-pc-patches/NAME.patch`; each is deleted once it has landed,
and a test it makes needless leaves `windows_unported_tests` in `cmake/registry.json` in
the same commit.

None is waiting. The Linux lead applied `hello-lab-options` after the merge of `tools`
batch 9; `quic-32-bit`, `windows-crypto` and `ntp-rate-kiss` on 2026-12-23,
after the merge of `hyperv`; the seven before them (`pools`, `upper-layers`, `web-arena`,
`web-host-crypto`, `linux-nodelay`, `quic-ring-copy`, `h3-send-ring`) earlier that day.
`web-no-traces.patch` was dropped, as its entry advised.
