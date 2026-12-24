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
- **Linux lead, hello-web's dashboard batch** (2026-12-24, under M5's path): 12g's server
  metrics panels, the UEFI display sink, the live log's line time, the event-log GIF.
- **Linux lead, M5's path** (2026-12-24): `examples/hello-web/`, `platforms/web-host/`,
  `libraries/net/web`, `libraries/net/http`, `libraries/net/http2`, `libraries/security/tls`,
  `libraries/net/ntp`; phases 11, 11b and 12g; `showcases/hello-web.md`. The PC asks here
  before changing one of these until M5 is declared.
- **PC lead, 12l batch 1** (2026-12-23): only the measured table in `pools`' guide, and
  corrections to the batch's guides as `core-defects` lands.
- **PC lead, 12l batch 5** (2026-12-24): guides, examples and READMEs of `libraries/net/`
  `dhcp`, `dhcp6`, `mdns`, `linklocal`, and later corrections to those of `dns`.
- **PC lead, `dhcp-defects`** (2026-12-24): `libraries/net/dhcp`'s headers, source and tests:
  a pause after a refused request, and offers of addresses that no host may have; the same
  of `libraries/net/dhcp6`. The web host uses both clients; their API does not change.
- **PC lead, `bus-defects`** (2026-12-24): `hal/bcm2835`'s `bsc.hpp`, `hal/rp2350`'s
  `i2c.hpp`, `hal/dwc2`, `libraries/platform/usb`'s `hid_keyboard.hpp`, with their tests,
  guides and READMEs; the guides of `i2c` and `i2s`; the bus demos of
  `platforms/aarch64-kernel`.
- **PC lead, what `gheap` retains** (2026-12-23, after `core-defects`): `libraries/core/gheap`,
  `hal/linux/gheap-linux`; decision 0205.
- **PC lead, `core-defects`** (2026-12-24): headers, source and tests of
  `libraries/core/` `sync`, `buffer` (`chain`, `shared_slice`), `random` (`between`) and
  `allocators` (`from_pmr`, `from_std`). No API that your claimed components call changes.
- **PC lead, `pool-release`** (2026-12-24): `libraries/core/allocators` (`pool.hpp`,
  `detail/`), decisions 0113 and 0235.
- **PC lead, tools batch 12** (2026-12-24, after `pool-release`): `tools/check.py`'s `list`,
  `tools/usage/`, `tools/boards.py`; `plan/tools.md` A41 and J61.
- **PC lead, phase 12n** (2026-12-23): its open items; `platforms/support/`.
