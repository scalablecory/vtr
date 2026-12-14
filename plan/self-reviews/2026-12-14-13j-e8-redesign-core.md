# Self-review: 13j E8, the redesign's first step (core and async-io)

- Date: 2026-12-14
- Task: decide per I/O concept, under decision 0096 item 4, what throws and what stays a
  value; reshape `io::result` and `io::completion`; rewrite the contract suites against
  the simulated implementations and convert those; keep main building with tracked
  adapters; write the family items.
- Plan item: `plan/phase-13j-exceptions.md`, E8, "The redesign itself", first sub-item.
- Branch: `worktree-agent-aa09ab20e9dc10126`, last commit 1fc4c7ed; merged as 9974d007.
- Lead's merge notes: merged clean; decisions, docs_check, source_lint and `ci.sh deps`
  pass on main. No fixes needed after the merge.

## Process

The order was: read decision 0096's item 4 and the concepts; write the per-concept
comments; reshape `error.hpp`, `completion.hpp` and `slot_awaiter.hpp`; rewrite the
suites; convert sim; find out at build time that callers broke; add the `legacy::`
forms; fix the callers; then lint, mutations and gates. The context ran out once in the
middle, after the caller tests.

What I would change:

- **Grep the callers of every simulated type before converting it.** I found the http,
  http2, tls-stream, ntp and quic test users only when the linux-gcc build failed
  (389 s). One `git grep "sim::stream\|sim::datagram_socket"` at the start would have
  told me that `basic_stream<bool>` with a `legacy::` alias was the shape needed, before
  I wrote the plain converted class and then templated it.
- **Run `source_lint.py` on the new headers as soon as they exist.** I ran it only at
  the end. It found 44 findings in my own code, all short names (`b`, `e`, `l`, `o`, `t`,
  `f`, `r`) copied from the old sim code's style. That cost about 15 Edit calls of
  renames and one more build. The old file was ratcheted; the new files were not, so
  every name I kept from it became a new finding.
- **Run tidy (the gate) once before the mutation run.** The first gate failed on a
  `bugprone-use-after-move` in a contract case I wrote (`big.reset()` after a
  conditional `std::move(big)`). That one gate cycle cost about 3 minutes and a second
  full gate run; `check.py lint` on the header alone does not run tidy.

## Inefficiency

- **The caller build was the big cost.** 389 s of linux-gcc for about 20 caller tests, a
  near-full tree build. It was needed once, but I could have avoided the rerun by
  getting the `legacy::` shape right first (above).
- **The final `ci.sh build-test linux-gcc` took 872 s** of the roughly 25 minutes of the
  final job. It ran sequentially after the three gates, as the brief required. It is
  correct, but it is the single biggest wall-clock item, and the gates already built most
  of it in their own trees.
- **One spec entry was INVALID: my own move.** I moved the stream code into
  `namespace detail`, which removed the `detail::` qualifier the existing mutation
  "abort delivers a reset" matched. `mutate.py --spec` reported it as INVALID only at
  the end of a 10-minute spec run.
- **Context:** the compaction lost the exact state of the reformatted `devices.hpp`, and
  one Edit failed on stale text after `lint --fix` had rewrapped a line. The fix was a
  Read, but it is a symptom: I ran `lint --fix` between Reads and Edits of the same
  file.

## Rework

- **`raising_ops` renamed to `raising_policy`.** The io concept and `sim::raising_ops`
  (the policy wrapper) had the same name. The README already said `raising_policy`, so
  the code was renamed to match. Cause: I named the concept before writing the sim side.
- **The `raise_failures` lease test passed for the wrong reason.** The completion was a
  temporary inside the `try`, and a temporary is destroyed during unwinding anyway. So
  the "released before the throw" check could not fail, and deleting
  `done.buffer.reset()` would have survived. I found it while writing the mutation, and
  fixed the test to name the completion outside the `try`. Cause: no rule says a lease
  check in a handler must hold the lease outside the `try`; it is the same class of trap
  as the `volatile` pointer.
- **Tidy's use-after-move** (above): fixed by scoping the lease in a block.
- **The `config-valid` release ratchet** named `vtr/sim/devices.hpp stream_config` after
  the struct moved to `stream.hpp`. The gate failed until I moved the entry. A ratchet
  keyed by file path breaks on every pure move.
- **The plan and the README** cited "phase 13j's E8" in code comments; `history` lint
  flagged three. I rewrote them.

## The work product

- **The `basic_stream<bool Throws>` template is a transition shape, not a design.** It
  doubles the sim stream's surface and puts `std::conditional_t` in every signature. A
  generic `io::legacy_stream<S>` adapter in async-io (proposed in the Streams item)
  would remove it, and it would serve the netstack and uring streams too. It is worth
  doing in the Streams item, not now.
- **The `converted_fixture` branches in the suites are the debt to watch.** Each
  converted case has an `if constexpr` with two bodies, and the unconverted one runs
  only on fixtures that are going away. Once the last family converts, every `else`
  branch and the marker go in one commit. The Clock and memory provider item is the
  natural place, as it is last and smallest.
- **`raise_failure`'s mapping lives in async-io's `error.hpp`, not in core.** That is
  right while `io::error` is async-io's enum. But `vtr::errc` already has the same
  codes, and core's `failure.hpp` could own the code-to-kind map for `errc`. I did not
  check whether another library needs the same map; an adversarial reviewer should.
- **Sizes are fine.** `devices.hpp` shrank by the split; `stream.hpp` is about 190
  lines and `backend.hpp` about 95, both under the limits.
- **No decision record.** The choices are applications of 0096's item 4, written at
  each concept.

## Scripts and tools

- **`tools/check.py lint --format-only` does not run tidy.** Proposal:
  `check.py tidy FILE...`, running clang-tidy-20 on the translation units that include
  the given header (from `compile_commands.json`). It prints the findings only. It
  would have caught the use-after-move in seconds instead of at the gate.
- **The callers of a type: a "who uses this name" query.** I ran
  `git grep "sim::stream\b\|sim::make_stream_pair\|sim::datagram_socket" | grep -v legacy::`
  three times. Proposal: `tools/check.py users NAME [--exclude PATTERN]`, printing
  component, file and line counts, grouped per component. It would have told me the
  scope of the caller rename before I started.
- **`mutate.py --spec` validates `from` strings only when it reaches each entry.**
  Proposal: `mutate.py --spec F --check`, checking that every `from` occurs exactly
  once in a second, without building. One run after a move or rename, before the
  10-minute spec run.
- **`source_lint.py` has no "new findings in this branch" mode.** The summary of 128
  failures in 11 files mixed ratchet-prune notices with my findings. Proposal:
  `source_lint.py --since main FILE...`, reporting only findings on lines the branch
  added.
- **A path-keyed ratchet breaks on a move.** `check_release`'s `config-valid` entry
  failed when a struct moved files. Keying by component and struct name, not header
  path, would survive a split.

## Instructions

- **The brief's "Use mutations for every changed contract case" is ambiguous.** A
  contract case lives in a shared header and is proven by mutating an implementation
  the case runs against. I read it as one implementation mutation per changed case. The
  tests rule could say so: "a contract-suite case is proven by a mutation of an
  implementation it runs against, in that implementation's spec".
- **`.claude/rules/tests.md` on a mutation that cannot be killed is clear** ("record it
  as such in Verification ... don't drop the mutation"). But `mutate.py --spec` then
  exits 1 for the whole spec forever, so a reviewer rerunning it sees a failure.
  Recommendation: a `"expect": "survives"` field in the spec, which `mutate.py`
  reports as `[expected-survivor]` with exit 0.
- **The `errors.md` rule "A test of a throw path ... checks ... the lease back in its
  pool" needs one more line.** The check must hold the lease in an object that outlives
  the `try`. Otherwise unwinding releases it and the check cannot fail.
- **"Machine sharing: use `nice`"** was easy to follow. The serial
  gates-then-build-test job of about 25 minutes did not collide with the other worker
  that I could see.

## Answers to the lead's questions

### The family items: order, overlap and size

Where they overlap:

- netstack holds the TCP streams, listeners and UDP sockets: Streams and Datagrams both
  touch `stack.hpp` and the test fixtures in `netstack_test`.
- uring holds `tcp_stream`, `tcp_listener` and `udp_socket` in `net.hpp` and `net.cpp`.
- The suites are separate files per concept, except `report.hpp`, which every item may
  touch.

Order and parallelism:

1. **Streams first, alone, about 2 sessions.** It is the largest: netstack TCP and
   listeners, uring TCP, tls_stream, PL011, `scripted_stream` and `failing.hpp`, and the
   stream and socket source suites. It should also decide the generic
   `io::legacy_stream<S>` adapter, because http, http2, dns and the web-app compositions
   instantiate these streams and stay unconverted until E9. That choice shapes Datagrams
   too.
2. **In parallel with Streams, packet devices and block devices.** Neither touches
   netstack's socket code or uring's `net.cpp`.
   - Packet devices, about 1 to 2 sessions: virtio-net, e1000e and igb, GEM, LAN95xx and
     USB ECM, TAP, netstack's `offload_port`. Its overlap is netstack's `offload_port`
     test and `tap.hpp` in uring, which are different files from Streams'.
   - Block devices, about 1 session: NVMe, virtio-blk, SD, `block_file`, `memory_device`,
     the `check_block_*` helpers. It is independent of everything else.

   With the machine's limit of two build-heavy agents, run Streams with one of them,
   then the other.
3. **Datagrams after Streams, about 1 session.** It reuses Streams' adapter decision and
   conflicts with Streams in `stack.hpp` and uring's `net.cpp`. It needs an ICMP case
   in netstack (the surviving mutation).
4. **Clock and memory provider last, under half a session.** Nothing throws there; it is
   `noexcept` checks plus the final sweep of the suites' unconverted branches,
   `converted_fixture` and `byte_stream`'s `io::result<void>` form.

Total: about 5 to 7 sessions, as the boundary self-review estimated.

### `sim::legacy`: per family or one sweep?

Per family:

- **`legacy::stream` and `legacy::make_stream_pair` go with Streams**, if that worker
  converts the http, http2 and tls-stream tests to the throwing stream. Their failure
  tests (`http_failure_test`) catch the reset now and must catch `connection_failure`,
  so it is real test work, about a third of a session. If Streams chooses the generic
  `io::legacy_stream<S>` adapter instead, `sim::legacy::stream` becomes
  `io::legacy_stream<sim::stream>` and goes with E9's http item.
- **`legacy::datagram_socket` goes with Datagrams** for the same reason (ntp and quic
  tests).

A single sweep at the end would leave the legacy forms in place while each family's
real implementations are converted. That makes the sim twin and the real stream behave
differently under the same caller for weeks, which defeats the twin.

### Decisions I am unsure of, for an adversarial reviewer

1. **`closed` throws `state_conflict` for an operation pending at the stream's own
   `close()`.** I chose 4.6 (misuse: the owner closed what it was using; the cancel
   token is the value way to stop an op). But a common shape is one task reading while
   another closes the connection on shutdown. That reader now gets an exception at every
   orderly shutdown, which looks like an outcome the caller's control flow handles
   (4.2). Test a server's per-connection reader under shutdown: does it count a failure
   per connection?
2. **Accept keeps `closed` as a value but streams throw it.** The asymmetry is
   deliberate (the listener's end ends an accept loop as EOF ends a read), but the
   reviewer should check it against R3 and item 4.2 together.
3. **`connection_reset` on read throws.** Item 4.3 says line-rate peer input stays a
   value. A peer can send RSTs at line rate, so is a reset "input a peer sends at line
   rate"? I read 4.3 as covering per-packet input to a long-lived object; a reset ends
   the stream, so it is paid once per connection. A connection-flooding attacker could
   still make the server pay one throw per connection. The http server's handler
   boundary should be measured under a reset flood (one exception slot held per
   unwinding connection: four per core).
4. **ICMP-derived datagram codes stay values (4.3).** But `network_unreachable` for a
   local route that is missing is not forgeable, and is arguably 4.6. I folded it into
   4.2 ("one exchange of a retrying loop"). Untested anywhere (the survivor).
5. **`no_buffer_space` is a value everywhere (4.4), `no_space` always throws.** Check
   that no implementation reports a full device as `no_buffer_space`, which would turn
   an exhaustion that cannot be waited out into a silent retry spin.
6. **`canceled` maps to `state_conflict` in `raise_failure`.** It is reached only when a
   policy declares canceled not a value, which no policy does, since `is_outcome`
   always keeps it. A reviewer may prefer that it panics.
7. **The packet device's `try_transmit` throws `invalid_argument` for an oversized
   frame.** The limit is MTU+14, so a VLAN-tagged frame (+4) is refused. Check whether
   any caller sends 802.1Q frames through the sim port.

## Recommendations

- [script] `check.py tidy FILE...`: tidy on the translation units of a header, before
  the gate.
- [script] `mutate.py --spec F --check`: validate every `from` without building.
- [script] `mutate.py` spec field `"expect": "survives"`, reported with exit 0.
- [script] `check.py users NAME`: callers of a type grouped by component, for
  reshaping a shared type.
- [script] `source_lint.py --since main`: findings on added lines only.
- [script] key `check_release`'s `config-valid` ratchet by component and struct, not
  header path.
- [rule] `errors.md` / `tests.md`: a lease-released check in a handler holds the lease
  in an object outside the `try`.
- [rule] `tests.md`: a shared contract case is proven by a mutation of an implementation
  it runs against, kept in that implementation's spec.
- [skill] `new-library` (or a `reshape-shared-type` note): before changing a type other
  components use, list its users and decide the adapter first.
- [prompt] For the Streams family brief: decide `io::legacy_stream<S>` against
  converting callers before any code, and name the instantiation sites in the brief.
- [code] Consider moving the code-to-kind map for `vtr::errc` into core's
  `failure.hpp`, if a second library needs it.
