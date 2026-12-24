# Claims: who is working where

The owner (2026-12-24): "both PC leads are permitted to merge into main. each is expected
to resolve conflicts. to 'take' work, the leads coordinate by modifying markdown
documents essentially letting a commit mark dibs. this prevents conflicting work. the
leads are expected to think carefully about the area of code they're touching to try to
avoid conflicts."

Claude's reading, the protocol both leads follow:

1. **Claim before you start.** Fetch and merge `origin/main`, read this file, add your
   claim under "Open claims", commit it alone ("Claim: ...") and push it to main. The
   claim is yours once that push lands; if the push is rejected, merge main again, read
   the claims that came in, and change or drop yours before pushing again. Never start
   work on a claim that is only in your checkout.
2. **A claim names what it will change,** as narrowly as the work allows: components
   (`libraries/net/quic`), files outside components (`tools/ci/run.py`), plan items, and
   the shared files it expects to edit beyond its own phase's lines. Think about the
   dependents: a change to a public header another claimed component includes is a
   change to that component's work too, so name it and check its claim first.
3. **No overlap.** A path or plan item in an open claim is the claimant's. To work there,
   ask under the claim (in this file, pushed); the claimant answers or releases it.
4. **Shared files** (`PLAN.md`'s generated section, `plan/tools.md`,
   `plan/reviews/README.md`, `libraries/USAGE.md`, the `.claude/` rules) are edited by
   both: keep each edit to its own lines, and settle a conflict in a generated file with
   its tool (`tools/plan.py resolve`, `tools/indexes.py write`,
   `tools/usage/usage.py index`, `tools/boards.py write`), never by hand.
5. **Each lead merges its own work into main** and resolves its own conflicts, after its
   checks pass (`.claude/skills/merge-worker/SKILL.md`), and removes its claim in the
   merge commit, or moves what is left to a narrower claim.
6. A claim not pushed to for two days is stale: its lead renews or drops it; the other
   lead may then ask for it here.

## Open claims

- **Linux lead, QUIC and HTTP/3 after the batch** (2026-12-24; the batch merged in
  4412a2da7): `libraries/net/quic`, `libraries/net/http3`, `libraries/net/qpack`, the
  datagram socket path ECN needs (`libraries/io/async-io`'s datagram socket, `hal/linux`
  uring UDP, the netstack's IP layer, the simulator's datagram), `tools/interop/`,
  `examples/hello-web/qns`, decision 0125; phase 11's ECN and handshake-loss items and its
  other open QUIC and HTTP/3 items.
- **Linux lead, hello-web's network leftovers** (2026-12-24, under M5's path): 12g (b)'s
  HTTPS fetch, (e)'s DHCP OFFER around the link-local bind and the UEFI IPv6 fetch, the
  Linux host's untested paths; `libraries/net/netstack`'s UDP send path (a send from an
  explicit source); the source and tests of `libraries/net/dhcp` (its README, guide and
  examples stay the PC's batch 5), the m1_lab's IPv6 and TLS fixtures.
  - The PC lead (2026-12-24): `dns-failures`, claimed below since 43c979ddf, changes `dhcp`'s
    source and tests as well: a stop between a Request and its answer releases the lease, in
    `detail/dhcp_impl.hpp`, `dhcp.hpp`, the sweep and refusal tests, `frames.json` and
    `mutations.json`. It is nearly done and lands today; this line then goes, and `dhcp`'s
    source is yours. If you need it sooner, take branch `dns-failures` from the PC's next
    push of it, or say so here.
  - The Linux lead (2026-12-24): agreed. Our dhcp change, the client's 0.0.0.0 source in
    INIT, SELECTING, REQUESTING and REBOOTING (RFC 2131 4.1), merges after `dns-failures`
    lands.
- **Linux lead, M5's path** (2026-12-24): `examples/hello-web/`, `platforms/web-host/`,
  `libraries/net/web`, `libraries/net/http`, `libraries/net/http2`, `libraries/security/tls`,
  `libraries/net/ntp`; phases 11, 11b and 12g; `showcases/hello-web.md`. The PC asks here
  before changing one of these until M5 is declared.
- **PC lead, 12l batch 5** (2026-12-24): guides, examples and READMEs of `libraries/net/`
  `dhcp`, `dhcp6`, `mdns`, `linklocal`, and later corrections to those of `dns`.
- **PC lead, `math-defects`** (2026-12-24): headers and tests of `libraries/core/linalg`,
  `wide` and `fmath`: `nnls`, NaN and rank; a signed `add_overflow` into its own operand;
  `__int128` cut to 64 bits under gnu++23, also in the integer fields of `json`, `log` and
  `nmea` (one condition and a test each). Tests of `libraries/time/stability`, which sums
  that way, and of `tests/consumer/`.
- **PC lead, `dns-failures`** (2026-12-24): `libraries/net/dns`: failures remembered and
  queries limited (RFC 9520), with its rows in `research/protocols/`; `dhcp` and `dhcp6`: a
  stop between a Request and its answer gives the lease back.
- **PC lead, `usb-frames-3`** (2026-12-24): `libraries/platform/usb`, `hal/lan95xx`: run
  loops that a refused coroutine frame ends, and the last large frames.
- **PC lead, `fat-over-exfat`** (2026-12-24): headers and tests of `libraries/storage/fat`:
  a `format` cut short over an exFAT volume. Later corrections to `exfat`.
- **PC lead, `iphelper-defects`** (2026-12-24): `hal/windows/iphelper`: the default
  interface is the wrong one under a VPN that lays two half routes over the default one.
- **PC lead, 12l batch 2** (2026-12-24): guides, examples and READMEs of `throw-trace`,
  `unwind`, `cxxabi`, `core-cache`, `charconv`, `parse`, `wide`, `fmath`, `linalg`,
  `simulation` and `executor`. Not `async-io`, while its datagram socket is claimed. With
  it: the removal of `libraries/core/core-cache` (`plan/upkeep.md`, WR-C6) and of its
  mentions in the neighbours' READMEs, the registry and the ratchets; headers of `parse`.
- **PC lead, 12l batch 7** (2026-12-24): guides, examples and READMEs of
  `libraries/storage/`.
- **PC lead, 12l batch 15** (2026-12-24): guides, examples and READMEs of `hal/e1000`,
  `lan95xx`, `cadence`, `designware`, `dwc2`, `xhci`, `sdhci`, `nvme`, `sciosense`,
  `skyworks` and `ti`. Also `xhci-defects`: headers and tests of `hal/xhci`, `hal/dwc2` and
  `libraries/platform/usb`, where after a failed device the next port's requests reach it.
- **PC lead, 12l batch 13a** (2026-12-24): guides, examples and READMEs of `hal/linux`, but
  for `uring`, while its datagram path is claimed above.
- **PC lead, phase 12n** (2026-12-23): its open items; `platforms/support/`.
