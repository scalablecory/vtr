# Adversarial review: M4, the M1 web application over HTTP and HTTPS at once (2026-12-12)

Index: ids `M4R-`. Subject: M4: the web app over HTTP and HTTPS at once (repros: `.patch` beside it).

Scope: the M4 composition, `examples/web-app` serving plain HTTP on port 80 and HTTPS
(TLS 1.3, `tls` + `tls-stream`) on 443 under one connection budget, in its four
compositions (`web_app_linux_tls`, `web_app_tap_tls`, `web_app_uefi_tls`, the twin
`m1_sim_https` / `m1_sim_https_budget`), against the M4 definition
(`plan/milestones.md`) and the phase 10 item "M4 itself". Reviewer: a fresh session that
did not write the code. Base: `9be4c80f`. Findings are reported, not fixed.

Repros: `plan/reviews/2026-12-12-m4-web-app-https.patch` adds three test cases to
`examples/web-app/sim.cpp` (and pauses the HTTPS clients in `quiet_snapshot`, see M4R-6).
Apply it and run `tools/check.py test -p linux-clang m1_sim_https "review M4R"`.

## What was read

In full: `examples/web-app/https.hpp`, `app.hpp`, `native.hpp`, `uefi.cpp`,
`linux_sockets.cpp`, `linux_tap.cpp`, `linux_common.hpp`, `linux_tls.hpp`,
`test_credentials.hpp`, `CMakeLists.txt`, `tests/m1_test.py`, the README's HTTPS section,
`libraries/security/tls-stream/include/vtr/tls_stream/stream.hpp`; in `sim.cpp` the
application host, the resolver and browse, the HTTP and HTTPS clients, the attackers, the
world, the exhaustion driver and the HTTPS scenarios. Of the libraries it calls, read where
the composition depends on them: `http/server.hpp` (`server_config`, `connection`,
`serve` and its rejection path), netstack's `alloc_conn` (`stack_tcp.cpp:28-116`),
`on_tcp` and the SYN-cookie path (`stack_protocols.cpp:353-460`), `detach_conn`,
`after_change`, `tcp::config`; `tls::server_config`, `tls::clock_ref`,
`crypto::ecdsa::signer`, `crypto::secret`; the UEFI runtime's `abort()`
(`platforms/uefi-common/src/runtime.cpp:156-175`).

Sampled or not read: `sim.cpp`'s M1 scenarios (fault matrix, seven days), `bulk.hpp`,
`report*.hpp`, `interop_test.py`, `perf_test.py`, `soak_test.py`, the tls state machine
internals (reviewed in `2026-12-11-p10-tls.md`), the mDNS responder's multi-service code
(exercised, not read: see the `_https._tcp` check below).

Not run here (machine at load 40): the QEMU test `m1_uefi_https` and the netns tests
`m1_linux_sockets_https`, `m1_linux_tap_https`. Run: `m1_sim_https` (the review cases, the
flood case under mutation, the exhaustion matrix), the footprint check below, a compiler
probe.

## What held

- **The budget arithmetic.** `admit()` (`https.hpp:65-73`) keeps
  `active[i] + max(active[other], reserve) <= total`, so either listener holds at most 24
  and the other can always reach 8; `release()` mirrors every successful `admit()`; slots
  (24) match the most the budget admits on 443, and the slot is freed and the budget
  released in the same synchronous step after `quiesce()`. Mutating the reserve away
  (`std::max(other, reserve)` to `other`) is killed by `m1_sim_https_budget`.
- **Deadlines armed and checked.** The handshake deadline is checked with `active()` and
  a failed arm skips the handshake (`https.hpp:296-302`); the plain 503's write is skipped
  when its deadline fails to arm (`:222-226`); the accept loops back off on failure
  instead of spinning. A slow-handshake peer is bounded by the 10 s total deadline (not
  per read); after the handshake, `http::connection`'s idle/head/body/write deadlines
  apply over the TLS stream as over TCP (slowloris over TLS is bounded the same way).
- **Quiesce cannot hang on the native stack.** `state.close()` reaches
  `stack::detach_conn` (`stack_tcp.cpp:515`), whose `shutdown_write`/`abort` makes
  `can_write()` false, and `after_change` wakes a waiting writer (`:291-293`): the pump's
  transport write completes and `quiesce()` returns.
- **P10T-1's handshake path is not reachable in M4.** The server's first flight (chain
  of 457 bytes plus about 400) is written into an empty transport: 16 KiB of native send
  ring (`default_tcp_buffer`) or a kernel socket buffer. So `advance()`'s `need_room`
  during the handshake clears at once and the handshake deadline works. P10T-1's read path
  does apply (M4R-9).
- **Configuration with no default.** `https_config` holds a reference (`random`), a
  `tls::clock_ref` (no default constructor) and `tls_credentials` (no default
  constructor): leaving any out does not compile. `uefi.cpp` `#error`s without
  `VTR_WEB_APP_TLS_CREDENTIALS`. `tls::server_config::key` is a reference, so the signer
  is not copied; `crypto::secret` wipes on destruction, so the moved-from copies in the
  `expected`/`optional` hand-offs are wiped.
- **DRBG seeding.** Linux: `hmac_drbg::instantiate` from `getrandom_source`, exit on
  failure; UEFI: from `platform::entropy` (RDSEED/RDRAND), `return 1` on failure; the
  twin: from `seeded_source(seed ^ ...)`. No composition has a fallback seed.
- **`_https._tcp`.** A legacy-unicast DNS-SD browse in the twin gets the PTR, an SRV to
  port 443 on `vtr.local` and the A record (review case "_https._tcp is advertised";
  passes). No composition test checks it (M4R-8).
- **The exhaustion matrix holds for the TLS twin** once its quiet snapshot pauses the
  HTTPS clients: all 12 "m1-sim exhausted:" cases pass on `m1_sim_https` (M4R-6 for why
  that is not yet evidence).
- **`abort()`** (`runtime.cpp:162`) panics like `__cxa_pure_virtual`; libstdc++'s
  `__throw_bad_variant_access` under `-fno-exceptions` is its only caller and is
  unreachable (a variant cannot become valueless without exceptions). See M4R-11 for the
  other platforms.

## Confirmed bugs

### M4R-1: peers that vanish on one port fill the native TCP table and take the other port down for minutes (blocker)

`examples/web-app/native.hpp:14-21` (the claim), `https.hpp:268-271` (a refused TLS
connection closed gracefully), `libraries/net/netstack/src/stack_tcp.cpp:62-75` and
`:92-101`, `stack_protocols.cpp:377-381` and `:431-435`, `tcp.hpp:514`.

The budget bounds connections the app holds, not the TCP table under it. Every connection
the app closes (a refused TLS connection at once, an admitted one at its 10 s handshake
deadline, a plain one at its idle timeout or after its 503) is closed gracefully and
orphaned in FIN-WAIT-1 until the peer acknowledges the FIN. A peer that completed the
three-way handshake and then stopped answering (crashed, unplugged, or an attacker that
drops its own ACKs) never does: the FIN is retransmitted `max_retransmissions` (12) times,
about five minutes. FIN-WAIT-1 is not reclaimable (`reclaimable` takes TIME-WAIT, and
FIN-WAIT-2/LAST-ACK/CLOSING with nothing unacknowledged), and while any such "draining"
connection exists a SYN that finds the table full is dropped instead of evicting
(`:92-101`). With SYN cookies on, the SYN is answered statelessly, but the cookie's ACK
needs a slot from the same `alloc_conn`, which fails the same way, and is dropped
(`stack_protocols.cpp:379-381`). So 48 such connections on port 443 starve port 80
completely; the 16 "extra" entries (`native.hpp`'s stated reason for 48) are consumed
like the rest.

Repro (the patch's "review M4R-1"): 56 attacker hosts each open one connection to 443 in
the twin and go deaf right after the handshake; the 1,000 plain clients carry on.

```
vanishing peers opened 56; app table 48 of 48; budget plain 0 tls 0;
next 3 min plain ok 0 failed 909; syn cookies sent 1234 accepted 0
app connections by state: fin_wait_1:48
minute 4 after: plain ok 0   minute 5 after: plain ok 0   minute 6 after: plain ok 679 ...
```

Port 80 served nothing for about 5.5 minutes after 56 connections; an attacker repeating
the wave every five minutes holds it down indefinitely, and the same works from port 80
against 443. The budget shows 0 active on both sides throughout: the app is idle while the
table is full. Affects the TAP and UEFI compositions and the twin (the same stack and
table); the Linux sockets composition is not affected (the kernel owns the table). The
plaintext M1 builds have the same exposure on their one port (32 entries), but there no
cross-listener claim is made.

The existing flood tests cannot see it: their silent peers are well-behaved TCP stacks
that acknowledge the FIN and close when they read EOF (`hog()` in `sim.cpp`; `m1_test.py`'s
`socket.create_connection`), so every closed connection reaches FIN-WAIT-2 or TIME-WAIT
and is reclaimable.

Possible directions (for the fix, not decided here): let `alloc_conn` reclaim the oldest
orphaned FIN-WAIT-1/CLOSING connection when the table is full (as Linux bounds orphans with
`tcp_max_orphans` and `tcp_orphan_retries`), or bound an orphan's FIN retransmissions far
below 12; reset rather than close a refused TLS connection; and make the twin's flood
include peers that stop acknowledging.

### M4R-2: in the TLS builds a plain connection over the budget gets a reset, not its 503

`examples/web-app/https.hpp:209-229`, `app.hpp:46` and `:188`, README `:68-69`.

`https_server::accept_plain` writes the 503 inline and closes at once. The plaintext
builds go through `http::serve`, whose `lingering_rejections` (the app sets 2) moves a
rejected connection into a task that shuts down writing and drains the request before
closing, so the close is not a reset (`server.hpp:501-528`, tested in `http_test.cpp:1624`).
The TLS builds' accept loop ignores `http_cfg.lingering_rejections`: a client whose
request arrived before the close gets an RST (RFC 9293 3.10.4) and usually never sees the
503. The README says "Over the budget, a plain connection gets a 503". `frame_users` and
`timers_needed` still reserve room for the lingering tasks that never run.

Repro (the patch's "a plain client over the budget gets its 503, not a reset"): port 80
held at 24 by hogs, 10 probes each sending `GET /` after connecting:
`plain over the budget: 0 answered 503, 10 reset; plain active 24`.

### M4R-3: the Linux TLS builds do not wipe the private key's other copies

`examples/web-app/linux_tls.hpp:51-61` and `:102-139`.

- `std::memset(d.data(), 0, d.size())` on the parsed scalar, a local about to die, is a
  dead store: GCC 14 -O2 removes it (probe below; Clang 20 keeps no copy of `d` in this
  shape, but that is the optimizer's choice, not a guarantee). `crypto::wipe`
  (`crypto/bytes.hpp:48`) exists for this.
- The key file's hex text stays in freed heap: `auto key = read_file(o.key)` (a
  `std::vector`) is never wiped, nor is `read_file`'s 4 KiB stack buffer or stdio's FILE
  buffer (`setvbuf(f, nullptr, _IONBF, 0)` or `read(2)` would avoid the latter).
- `uefi.cpp:395-398` copies the compiled-in key into a local `d` and never wipes it (moot
  while the key sits in `.rodata`, but the same pattern).

Probe: `wipe.cpp` (in the review's scratch; the pattern of `linux_tls.hpp:113-139`):
`g++-14 -O2 -S` emits the 32-byte copy to the stack, the call to `from_private`, and no
store to clear it afterwards.

## Incomplete mechanisms, untested claims and hazards

### M4R-4: the plaintext footprint gates do not forbid the cryptography

`examples/web-app/CMakeLists.txt:11-12`. `m1_forbid_tls` forbids `vtr::tls::`,
`vtr::x509::`, `hmac_drbg`, `https_server` and `connection_budget`, but not `vtr::crypto::`
(SHA-2, HMAC, HKDF, AES-GCM, ChaCha20-Poly1305, X25519, P-256/ECDSA): a plaintext build
that pulled any primitive in through a shared header would pass. Proof: `crypto_example`
(6 `vtr::crypto::` symbols: SHA-256, HMAC) passes `footprint.py check` with exactly the
`m1_forbid_tls` list. The plaintext binaries have no `vtr::crypto::` symbol today
(`web_app_linux`, `web_app_tap`: 0; `web_app_linux_tls`: 236), so adding the forbid is
free. M4 item 5 is met to the letter ("no TLS, X.509, DRBG") but strict pay-for-use is
about the code, and the primitives are most of it (249 KB of the TLS image's code).

### M4R-5: no test shows the handshake deadline closing a silent connection

`https.hpp:296`. Mutating the deadline to 100,000 s survives `m1_sim_https_budget`
(`tools/mutate.py`, `[SURVIVED]`): the hogs are closed by the harness (`stop_hogs`) or
read EOF and close, so the flood still holds exactly 24 and the other port is served.
`m1_test.py` closes its own 30 sockets after 1 s. A check that the flood's connections
were cycled by the server (`hogs_opened` well above 30 over five minutes, or
`https.handshake_failures > 0` while the hogs are still running) would kill it.

### M4R-6: the TLS twin has no resource-exhaustion coverage in ctest

`examples/web-app/CMakeLists.txt:197-206`, `sim.cpp` `quiet_snapshot`. Only "both
ports" and "a flood" are registered for `m1_sim_https`; the 12 "m1-sim exhausted:" cases
run only in the plaintext twin. Run on the TLS binary, "timer heap full" fails
(`app_conns 29/33` in its before/after snapshot) because `quiet_snapshot` pauses the
plain clients but not the HTTPS ones, so the snapshots are not quiet. With both paused
(the patch), all 12 pass on `m1_sim_https`, but they check nothing of the HTTPS side
(handshakes refused under a full heap or empty frame classes, TLS slots back to 0, the
HTTPS clients served after recovery). The two heap-full mutations of `https.hpp`
(`:297`, `:223`) were "killed" only by the executor's unchecked-deadline assertion
(`executor.hpp:222`) in a run that failed anyway, so they are not evidence either.

### M4R-7: the only TLS image is a test image, and nothing stops it from shipping

`examples/web-app/CMakeLists.txt:31-33`, `uefi.cpp:114-117`, `linux_tap.cpp:88-91`,
`test_credentials.hpp`. The plaintext image is split into `web_app_uefi` (shipped: no
`/stats`, checked by `m1_uefi_shipped`) and `web_app_uefi_test`. The TLS image has one
target, `web_app_uefi_tls`, built with the public test key (the scalar 0x6006) and serving
`/stats` on both ports; the TAP and Linux TLS builds also serve `/stats` where the shipped
`web_app_tap` does not. Nothing marks the credentials as test-only in a way a build can
check (a `test_only` constant the shipped configuration `static_assert`s against, or a
boot banner), and there is no shipped TLS configuration whose gates forbid
`web_app::credentials::` or the stats route. "Never deploy it" is only a comment.

### M4R-8: the image's credentials hold one certificate, and no composition checks the key against the leaf

`uefi.cpp:405-406` builds the chain as `{leaf}` from the header, so the image cannot serve
an intermediate CA although `https_config` takes a chain (the Linux builds can).
`https_server`'s constructor (`https.hpp:132-143`) checks the chain's size, not that the
key's public half matches the leaf's SubjectPublicKeyInfo: a mismatched key (a key file
with a stray `0x`, which the hex parser reads as a `0` nibble) starts cleanly and fails
every handshake at the client. `_https._tcp` (correct in the twin, above) is checked by no
composition test: `m1_test.py` and the twin's resolver browse `_http._tcp` only.

### M4R-9: P10T-1 lets 24 TLS clients hold every HTTPS slot for good (impact of a known issue)

Not new (P10T-1, `plan/reviews/2026-12-11-p10-tls.md`); recorded for M4. After the
handshake, a client that sends KeyUpdate(update_requested) records and keeps a zero
receive window fills the 16 KiB send ring and then `out`; the read waits on
`reader_wait_` and ignores the HTTP idle deadline's cancellation. 24 such clients hold all
TLS slots (and 24 TCP entries, ESTABLISHED) for as long as they answer window probes: HTTPS
is down, plain HTTP keeps its reserve of 8. With M4R-1, those 24 entries also count
against the table. The fix in progress for P10T-1 closes this; M4's flood tests do not
cover it.

### M4R-10: the TLS build's sizing comments no longer describe it

`app.hpp:49-58` counts "one backoff per accept loop (HTTP and the two bulk services)";
the TLS builds have a fourth accept loop (the Linux sockets TLS build has HTTP, HTTPS,
discard, chargen). Within the margin of 256 timers, but the arithmetic the comment states
no longer matches. `frame_users` counts `lingering_rejections`, which the TLS builds never
use (M4R-2), and nothing counts a TLS connection's extra frames (handshake, `fill_input`,
the read/write tasks; the pump's starter frame goes to the platform default): the twin's
flood case shows no fallback, but with silent peers that never reach the HTTP phase.

### M4R-11: `abort()` exists only in the UEFI runtime

`platforms/uefi-common/src/runtime.cpp:162`. The TLS record layer's `std::variant` reaches
libstdc++'s `abort` under `-fno-exceptions`; `aarch64-kernel`, `mps2-an505` and
`riscv32-virt` runtimes define `__cxa_pure_virtual` and `terminate` but no `abort`, so a
TLS build on those platforms will fail to link (or, on a toolchain whose newlib provides
one, call newlib's). A hazard for phase 13b/14 work, not an M4 defect.

## Documentation that disagrees with the code

- README `:68-69` "Over the budget, a plain connection gets a 503": it gets a reset when
  its request has arrived (M4R-2).
- README `:71-73` and `native.hpp:14-16`, the 16 extra entries keep the table from filling
  against the other listener's reserve: true only for peers that acknowledge FINs (M4R-1).
- README `:96-105` and the M4 definition item 4, "floods each port with 30 silent
  connections": the floods are of cooperative peers (they acknowledge the server's FIN and
  close on EOF), which is the case M4R-1 is not.

## Mutations run

| Mutation (`examples/web-app/https.hpp`) | Test | Result |
|---|---|---|
| reserve removed from `admit()` | `m1_sim_https` "a flood" | killed |
| handshake deadline 10 s to 100,000 s | `m1_sim_https` "a flood" | **survived** (M4R-5) |
| handshake run without checking `dl.active()` | "m1-sim exhausted: timer heap" on `m1_sim_https` | killed only by an assertion, in a failing run (M4R-6) |
| plain 503 written without checking `dl.active()` | the same | the same |

## Status changes for the owner

- `plan/phase-10-tls-m4.md`, "M4 itself": `partial: neither listener starves the other
  within the budget, but on the native compositions peers that stop acknowledging fill the
  TCP table and take the other port down for minutes (M4R-1); plain connections over the
  budget are reset instead of answered 503 (M4R-2)`.
- `plan/milestones.md`, M4 item 2 ("One connection budget, no starvation"): not met for
  `web_app_tap_tls`, `web_app_uefi_tls` and `m1_sim_https` (M4R-1); met for
  `web_app_linux_tls`.
- M4 item 5 (pay-for-use): met as worded; the gate misses `vtr::crypto::` (M4R-4).
- M4 item 4: `untested: the handshake deadline (M4R-5); _https._tcp in any composition
  test (M4R-8); the exhaustion matrix on the TLS twin (M4R-6)`.

Changing the milestone's status is the owner's decision. Each finding goes into the plan
(phase 10's open items or the next phase's carried items) with this report's path and
its id.
