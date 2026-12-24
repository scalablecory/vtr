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
- **Linux lead, closing 12g's dashboard item (i)** (2026-12-24, under M5's path):
  `libraries/net/netstack`'s TCP send path and its config (lending, a user timeout),
  `quic::driver`'s advertised receive size, `tools/screenshots/`, the event-log GIF; the
  (i) sub-items on `owned_room`, the non-acknowledging peer and `stream_request`.
- **Linux lead, M5's path** (2026-12-24): `examples/hello-web/`, `platforms/web-host/`,
  `libraries/net/web`, `libraries/net/http`, `libraries/net/http2`, `libraries/security/tls`,
  `libraries/net/ntp`; phases 11, 11b and 12g; `showcases/hello-web.md`. The PC asks here
  before changing one of these until M5 is declared.
- **PC lead, 12l batch 1** (2026-12-23): only the measured table in `pools`' guide, and
  corrections to the batch's guides as `core-defects` lands.
- **PC lead, 12l batch 5** (2026-12-24): guides, examples and READMEs of `libraries/net/`
  `dhcp`, `dhcp6`, `mdns`, `linklocal`, and later corrections to those of `dns`.
- **PC lead, `dhcp-frames`** (2026-12-24, after batch 5's guides of both): the headers, source
  and tests of `libraries/net/dhcp` and `dhcp6`: `run`'s coroutine frame under Clang, 30 KB
  in `dhcp6`. Their API does not change.
- **PC lead, what `gheap` retains** (2026-12-23, after `core-defects`): `libraries/core/gheap`,
  `hal/linux/gheap-linux`; decision 0205; `libraries/core/allocators`' `paging.hpp`.
- **PC lead, `consumer-build`** (2026-12-24): `cmake/vtr.cmake` and the install rules,
  `tools/release/package_test.py`, `libraries/core/allocators`' and `hal/linux`'s CMake
  lines for the hosted page source: using vtr from a project outside the tree, where a
  second `add_subdirectory` fails and an installed `pools` does not link.
- **PC lead, `mdns-defects`** (2026-12-24): `libraries/net/mdns`'s headers, source and tests:
  a second `run()`, which host names are valid, and its coroutine frames.
- **PC lead, `fat-defects`** (2026-12-24, after the guide of `fat`): `libraries/storage/fat`'s
  headers, source and tests: what a torn directory sector does to synced data.
- **PC lead, 12l batch 2** (2026-12-24): guides, examples and READMEs of `throw-trace`,
  `unwind`, `cxxabi`, `core-cache`, `charconv`, `parse`, `wide`, `fmath`, `linalg`,
  `simulation` and `executor`. Not `async-io`, while its datagram socket is claimed.
- **PC lead, 12l batch 7** (2026-12-24): guides, examples and READMEs of
  `libraries/storage/`.
- **PC lead, phase 12n** (2026-12-23): its open items; `platforms/support/`.
