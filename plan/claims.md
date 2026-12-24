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

- **Linux lead, QUIC and HTTP/3 batch** (worker branch, 2026-12-23): `libraries/net/quic`,
  `libraries/net/http3`, `libraries/net/qpack`, the datagram socket path ECN needs
  (`libraries/io/async-io`'s datagram socket, `hal/linux` uring UDP, the netstack's IP
  layer, the simulator's datagram), `tools/interop/`, `examples/hello-web/qns`, decision
  0125; phase 11's QUIC, HTTP/3 and external-evidence items, WR-T7.
- **Linux lead, the tiers** (worker branch, 2026-12-23): `tools/ci/`, `tools/ci.sh`,
  `tools/tests/test_ci_*.py`, `tools/tests/test_deps_reach.py`, their mutation specs;
  `plan/tools.md` E25 to E28.
- **Linux lead, M5's path** (2026-12-24): `examples/hello-web/`, `platforms/web-host/`,
  `libraries/net/web`, `libraries/net/http`, `libraries/net/http2`, `libraries/security/tls`,
  `libraries/net/ntp`; phases 11, 11b and 12g; `showcases/hello-web.md`. The PC asks here
  before changing one of these until M5 is declared.
- **PC lead, 12l batch 1** (2026-12-23): guides, examples and READMEs of `libraries/core/`
  `time`, `pools`, `arena`, and later corrections to those of the batch's other components.
- **PC lead, 12l batch 5 and `dns`'s defects** (2026-12-24): `libraries/net/dns` with its
  headers, source and tests; guides, examples and READMEs of `libraries/net/` `dhcp`,
  `dhcp6`, `mdns`, `linklocal`.
- **PC lead, 12l batch 10, the buses** (2026-12-24): guides, examples and READMEs of
  `serial-bus`, `i2c`, `spi`, `i2s`, `gpio`, `pwm`, `adc`, `usb`.
- **PC lead, `coro-gheap`** (2026-12-23): `libraries/core/coro`, `libraries/core/gheap`,
  `hal/linux/gheap-linux`, `libraries/net/dns`'s `connect.hpp`, `detail/connect_impl.hpp`
  and `detail/race.hpp`; decisions 0040 and 0205. `coro`'s headers are in everything
  asynchronous: its dependents run in outer before it is merged.
- **PC lead, `core-defects`** (2026-12-24, after `coro-gheap`): headers, source and tests of
  `libraries/core/` `sync`, `buffer` (`chain`, `shared_slice`), `random` (`between`) and
  `allocators` (`from_pmr`, `from_std`). No API that your claimed components call changes.
- **PC lead, `pool-release`** (2026-12-24): `libraries/core/allocators` (`pool.hpp`,
  `detail/`), decisions 0113 and 0235.
- **PC lead, tools batch 12** (2026-12-24, after `pool-release`): `tools/check.py`'s `list`,
  `tools/usage/`, `tools/boards.py`; `plan/tools.md` A41 and J61.
- **PC lead, phase 12n** (2026-12-23): its open items; `platforms/support/`.
