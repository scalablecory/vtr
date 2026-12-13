# 4. Comments: do they let an agent succeed with less context?

**Short answers to the owner's two questions.**

*Does the code have high-value comments?* Yes, in most of it, and of an unusual kind:
the file-header comments are the best asset in the repository. They state contracts
that no signature can carry. The exceptions are the eleven audio libraries (everything
in `libraries/media` except `color`), which have almost none, and the gaps between the
good comments described below.

*Does every type and function have a comment saying what it does?* No. About 37% of
public types and 48% of public multi-line functions do
([chapter 2](02-measurements.md), section 2.2). Whether that is a problem depends on
which part is missing, and this chapter argues that the answer is "the part that
matters, in a few important places", not "write all the missing ones".

## 4.1 What the good comments look like

Every reviewer independently picked file headers as the exemplars. A sample:

| Where | What it gives an agent |
|---|---|
| `io/concepts.hpp:1-15` | The five rules every lease-taking operation follows: who owns the buffer, what abandonment does, what a cancelled read reports |
| `io/op_table.hpp:1-16` | The life of an operation slot as a state walk |
| `coro/frame.hpp:1-29` | The allocation order and a table of the trailer encodings |
| `crypto/detail/mp.hpp:1-18` | What is constant time, what is assumed public, aliasing and ranges |
| `crypto/detail/declassify.hpp` and its six call sites | Every place a secret-derived value becomes public, named and greppable |
| `tls/client.hpp:12-42`, `server.hpp:19-36` | Every check with the alert it raises, in one table |
| `tls/connection.hpp:6-50` | The step protocol, including a re-presentation rule no signature could express |
| `fat/fat.hpp:11-33` | Write ordering, what a power cut leaves, and why the `*_step` functions are not coroutines |
| `servo/two_dac.hpp:1-59` | The model, the bound as an inequality, calibration and saturation, before any code |
| `estimation/clock_model.hpp:1-18` | State, transition and noise matrices with the paper cited |
| `http/pipeline.hpp:1-67`, `quic/connection.hpp:1-17` | Input, output, errors and failure, with borrowed lifetimes |
| `examples/web-app/rpi_app.hpp:1-14` | What the file owns, what stays elsewhere, and why the split exists |
| Driver headers across `hal/` | Datasheet and revision, init order, poll or interrupt, bounded waits, what the register model does not model |

Three properties make these valuable to an agent in particular:

1. **They say what the code cannot.** Ownership, ordering, units, the failure meaning of
   each return, and the reason for a choice an agent would otherwise "simplify" away
   (`fat.hpp`'s stack-overflow note; `signal_filter/section.hpp:41-43`).
2. **They cite the source at the line.** 2,369 comments name a specification section.
   In `net` code that is one comment in six. An agent can check the code against the
   RFC without searching for where the rule came from.
3. **They are honest about limits.** "Not supported", "Known hazards" and bounded waits
   are stated instead of implied.

Two more practices deserve to become rules: test names are sentences (3,475 cases, mean
66 characters, such as "join does not return while a child spawned after the wakeup
lives"), and there is not one `TODO` in the tree.

## 4.2 Findings

### AW-9. The contract is at the top of the file, and agents read the middle (high)

The transcripts show how the code is actually read: in windows of 50 to 200 lines
around a search hit, almost never whole ([chapter 8](08-sessions.md)). `stack.hpp` was
read 79 times and once whole. So the comment that matters most is the one within a
screen of the declaration being changed, and that is where coverage is thin:

- `class stack` (`net/stack.hpp:656-1523`) has about 200 private members. The IPv4 core
  (`on_arp`, `on_ipv4`, `on_tcp`, `flush_conn`, `after_change`, `release_conn`,
  `detach_conn` and a dozen more) has no comment at the declaration, and ten fields
  have none ([notes 2](areas/02-net-lower.md), finding 4).
- `quic/connection.hpp`: about 15% of 75 private member functions are commented
  ([notes 3](areas/03-net-app.md), coverage table).
- `tls::detail::core`: half of its state fields have no comment (`pos_`, `rec_`, `len_`,
  `pending_record_`, `app_read_`, `ccs_pending_`), and client and server write ten of
  its fields directly ([notes 4](areas/04-security-storage.md), finding 5).
- `coro/task.hpp`: "await once, rvalue only, and what destroying a suspended task does"
  is in the README, not the header ([notes 1](areas/01-core-io.md), coverage table).
- The foundations score lowest in the scan: `pools` 2 of 21 functions, `coro` 4 of 27,
  `simulation` 14 of 88, `uring` 24 of 117.

*Recommendation.* Not "comment everything". Adopt the comment rule of section 4.3
(its text is R-3 in [chapter 9](09-rules-and-skills.md); C3): a line per public type,
the contract on each public function that is not an accessor, a line per field that
holds state. A header essay stays, and the declarations it governs point back to it
("lifecycle: see the top of this file") so that a window read finds it. Apply it first
to the components named above and the lowest in the scan (D11), and report coverage
per component so that new code is held to it (B9). Splitting the largest headers into
declarations and bodies ([chapter 13](13-follow-up-questions.md), AW-42) attacks the
same problem from the other side: it brings the declarations within one read.

### AW-10. Unwritten load-bearing contracts (high)

These are the rules an agent must know to change the code correctly and that are
written nowhere near it. Each was found by a reviewer reading the code, not by a search:

| Contract | Where it lives in practice |
|---|---|
| After touching a TCP connection in the stack: `flush_conn(c)`, then `after_change(c)`, and `c` may have been released on return | 16 call sites in `netstack/src`; no declaration comment; `after_change` does five jobs and has no comment at its definition ([notes 2](areas/02-net-lower.md), finding 1) |
| The legal combinations of the seven `conn_slot` lifecycle flags | Only deducible from four functions |
| `exec::drain` waits only for `executor::spawn` tasks, not `task_scope` children or `run`'s task | The comment says "until no spawned task is left" ([notes 1](areas/01-core-io.md), finding 2) |
| `quic::connection::close()` and `migrate()` use the time of the last `receive`/`send`, which may be old | Nothing in the header ([notes 3](areas/03-net-app.md), finding 6) |
| A `server_config` passed to `http::serve` must outlive the server (a pointer is kept) | Said for `stats`, not for `cfg`; eight constructors in `http`, `http2`, `ntp` keep a config pointer without saying so ([notes 3](areas/03-net-app.md), finding 3) |
| IPv6 callers of `tcp::connection::set_path_mtu` must pass `mtu - 20` | One comment at one of four call sites ([notes 2](areas/02-net-lower.md), finding 3) |
| The TLS client's sent-extension bitmap only holds extension types below 64 | Nothing at the declaration ([notes 4](areas/04-security-storage.md), finding 6) |
| Which stored TLS secret is set and wiped by whom, on which side | README and a test; written twice with different details in client and server |
| The audio "wet stage" protocol is about 13 member names | The comment names four; a stage written to the comment compiles and is never ready ([notes 5](areas/05-time-media.md), finding 3) |
| xHCI's endpoint state is 13 booleans; which may be set together | The order of `if`s in two functions ([notes 6](areas/06-platform-hal.md), finding 11) |
| The gpsdo loop counts updates and calls them seconds; `tau` must be 1 | `tau` is a config field ([notes 5](areas/05-time-media.md), finding 7) |
| A status code the HTTP server answers with must be added to `reason_phrase` or it is sent as "Status" | Nothing near `send_error` |
| Footprint gates match substrings of internal function names; a rename may turn a gate off | Nothing at the named functions (partly suspected; [notes 4](areas/04-security-storage.md), finding 8) |

*Recommendation.* Write these thirteen where they stand: each is a comment of two to
six lines (D2). Where the contract can be made code, do that in the same item instead
of a comment: a `touched(c)` wrapper for the netstack pair, a `wet_stage` concept, a
`static_assert` over the extension codes. Then add one question to the
`adversarial-review` skill, because a fresh reviewer is who finds these: "What did you
have to work out from several call sites that no comment told you? Each one is a
finding" (C6).

### AW-11. About eighty comments and README lines are wrong (high)

The seven code reviewers checked comments against the code as they read and tabulated
81 that are wrong or stale: 17 in `core` and `io`, 11 in the lower network stack, 11 in
the application protocols, 4 in security and storage, 9 in time and media, 11 in
platform and hal, 18 in compositions and the build. They read perhaps a fifth of the
tree in depth, so the whole tree probably holds several times as many; that is an
extrapolation, not a count. The research is specific that
this is the costly kind of defect: wrong documentation hinders a model's understanding
of code, and missing documentation mostly does not ([chapter 1](01-research.md), P18).

The causes repeat:

- **A README repeats what a header says, by hand, and the copies diverge.**
  `core/README.md` lists `load_be64`, which does not exist; telemetry's README says
  format version 1 and the code says 2; `async-io`'s README credits the simulator with
  an offload port that is in netstack's tests. Seven such errors in sixteen READMEs
  ([notes 1](areas/01-core-io.md), finding 1).
- **A comment names future work that has since happened.** "Phase 7 adds cross-core
  queues" (they exist), "IPv4 today, IPv6 later" (`ipv6_endpoint` exists), "Full NTP is
  phase 13" in the umbrella header of a directory that contains it, "the `coro-alloc`
  branch" (merged).
- **A declaration was inserted between a comment and its subject** (AW-12).
- **A rename or split did not reach the prose.** `quic/connection.hpp` twice names an
  accessor `close_info()` that is `close_reason()`; `stack.hpp` says which `.cpp` holds
  a group of methods and two of the four pointers are wrong after the split.
- **A review corrected what a primitive does, and one of four comments was updated.**
  The RLS "prior" only caps covariance and pulls nothing back; `gpsdo/compensation.hpp`
  says so, and `regression.hpp`, `servo/actuator.hpp` and `oscillator/model.hpp` still
  state the old belief ([notes 5](areas/05-time-media.md), finding 6).

*Recommendation.* The tables in the area notes (each set has one, headed "Wrong or
stale comments and docs") are a ready work list; fix them one area per commit (A2). To stop the
recurrence: (a) READMEs stop restating API lists and point at headers (D20); (b) the
release check verifies that every backticked identifier followed by `(`, every `.hpp`
path and every test name in a component README is found in the tree (B5; the reviewer
estimates this catches five of seven README errors); (c) comments do not name future
work or phases (AW-13, B4); (d) the `adversarial-review` close-out adds "when a
finding changes what a function is understood to do, grep its callers' comments" (C6).

### AW-12. Comments sit above the wrong declaration (medium)

Four verified in one slice, all by the same mechanism: "Builds a client message into
`out`" is above `struct request_fields` and `build()` twelve lines below has nothing
(`dhcp.hpp:323`); the DHCP state-walk comment is above a `using`; mdns's label rule is
above `set_state`; "Accept loop" is above `concept spawner`
([notes 3](areas/03-net-app.md), finding 5). An agent reading a declaration and the line
above it gets the wrong contract or none. The likely cause is inserting a declaration
with an exact-string edit, where the insertion point is chosen by the text before it;
that was not checked against the commits.

*Recommendation.* Move the four, and scan for the rest (A3). A line in the comment
rule (R-3, C3): "when you insert a declaration, check that the comment above the
insertion point still sits on its subject". A cheap lint (B16): a comment block whose
first word is a third-person verb ("Builds", "Returns") directly above `using`,
`struct`, `enum` or `concept`.

### AW-13. Comments cite reviews, phases and dates instead of saying the thing (medium)

447 comments cite a review finding by id, 75 name a plan phase and 54 carry a date; 23
test names and five test-section banners are named after the review that asked for them.
No earlier count exists to give a trend, but the mechanism adds to them: a fix commit
cites the finding it answers in the code, and 44 review reports have been written in
eight days.

Most of these comments also state the reason, and then the id is only noise. The
harm is in three cases:

- **The id is the whole description.** `(L5.16)`, "items F3 and F4", "(review C-G4)",
  test sections `// --- P9R-17 ---`. `NM-17` is cited ten times and appears in no file
  under `plan/reviews/` ([notes 5](areas/05-time-media.md), finding 9).
- **The comment narrates what the code used to do.** "the narrower model this device had
  before the storage review", "used to walk", "had no test", "(review M3T-2: NaN
  before)". The agent needs the rule, not the history.
- **The comment promises a phase.** These are the ones that go stale (AW-11).

*Recommendation.* The rule every reviewer proposed independently: a comment states the
invariant; review ids, phases and dates belong in the commit message, the CHANGELOG and
the plan. Decision numbers stay, because a decision record is a stable document and the
"why" an agent needs. The rule is a line of R-3 (C3). Enforce it with a lint on `.hpp`,
`.cpp` and `.cmake` comments and on `TEST_CASE` names (`\b[A-Z][A-Z0-9]{1,5}-\d+\b`,
`phase \d+`, `review 20\d\d`), as a ratchet: the existing hits are recorded and may
only shrink (B4).

### AW-14. Things that must change together carry no pointer to each other (medium)

Found mirrored with no note at either end: the twelve exhaustible resources of the web
app's twin, listed in two CMake loops, an enum and the test names; contract-suite case
tables kept in three places and tied only by a count; a test epoch date in five files
including a Python tool; `604800` and the AEAD tag size `16` as repeated literals; four
places to touch to add a TCP counter to the stack; strings a Python test waits for,
printed from four C++ files; tables in production headers generated by a script in
`tests/` with nothing that reruns it
(notes [1](areas/01-core-io.md) finding 7, [2](areas/02-net-lower.md) finding 4,
[4](areas/04-security-storage.md) finding 7, [5](areas/05-time-media.md) finding 13,
[7](areas/07-composition-build.md) findings 5 and 9).

The tree also shows the right way: `telemetry/counters.hpp:5-7` names the two readers
of its text format, and `allocators/pool.hpp:53-72` turns a must-match-across-
translation-units rule into a link error.

*Recommendation.* A line of the comment rule (R-3, C3): a table, constant or format
that another file must match names that file in a comment at both ends, and prose
names a constant, never repeats its value. Place the pointers for the instances
listed above together with those for the forked blocks of AW-17 (D1); where a
`static_assert` or a test can compare content instead of a count, add it in the same
change.

### AW-15. Numbers without names, units or sources (medium)

Mostly well handled in `time` and `color`, which annotate their constants. The
exceptions are concentrated: `contour/model.hpp:22-37` is a circuit as bare component
values and letters `a` to `e`, with no units, schematic or derivation; three dB
conversions are unnamed 19-digit literals with power and amplitude mixed; gpsdo's filter
covariance resets are `{1e-6, 1e-12, 1e-18}`; positional initializers of four doubles
(`clock_noise`); DHCP option codes as literals where `dhcp6` has `namespace option`;
QUIC header bits and `max_datagram_size - 64` written three times; `max_spki = 91, 120,
44` with no derivation
(notes [3](areas/03-net-app.md) finding 8, [4](areas/04-security-storage.md) finding 7,
[5](areas/05-time-media.md) findings 2, 5 and 8).

*Recommendation.* Three lines for the scoped code rule (`code.md`, C3): a literal with a
physical meaning or more than six significant digits is a named constant with its
unit and source; config fields carry units in their names (`fast_seconds`,
`onset_width_db`: the one audio convention the time code should adopt); structs of
several doubles use designated initializers. Fix the instances listed above (D16).

### AW-16. In the audio libraries the README is the only documentation (high for that area)

The eleven audio libraries were written in a different session lineage and it shows in
one measure: their public headers are 1 to 8% comment lines against 12 to 26% in the
time libraries. 16 of the 17 public headers under `libraries/` and `hal/` that start
with no file comment are theirs. `audio_process/cascade.hpp` is 367 lines with three comments. Every
contract lives in dense README prose, far from the symbol, which a window read of the
header never meets ([notes 5](areas/05-time-media.md), finding 1).

*Recommendation.* A pass over the eleven libraries' headers (D11): a file header, one
line per public type and function, and the stage protocol written as a concept. This
is the clearest case for the comment rule (R-3), and B9 keeps new headers from
arriving the same way.

## 4.3 Should every type and function have a comment?

A rule that says so is easy to state and to check, and three things argue against it.

- The evidence is that wrong documentation hurts and missing documentation mostly does
  not. A mandate to comment everything produces comments that restate the name
  ("Returns the size"), and those are the ones that go stale unnoticed.
- 1,493 public functions are one-line accessors and 284 types are register tags. A
  comment on each adds 1,800 lines an agent must read past.
- This code base's test names and type names already carry a lot. `[[nodiscard]]
  bool full() const` needs nothing.

What the evidence supports is narrower and checkable:

1. Every public header opens with a comment: what it is, its contracts, its sources.
   (17 fail today.)
2. Every public class, struct, enum and concept with a body has a line saying what it
   is for. (972 of 1,555 lack one today; this is the largest piece of work, and the one
   with the best return, because the type name is what an agent searches for.)
3. Every public function that is not a one-line accessor states its contract, unless
   the header essay covers it and the declaration points there.
4. Every data member that holds state across calls says what it holds.
5. Nothing is required of one-line accessors, operators, tag types or private helpers
   whose name and signature say it all.

A coverage scan like the one in chapter 2 can check rules 1 to 3. Run it in `lint` as a
ratchet (B9): the declarations that lack a comment today are recorded per component
and that list may only shrink, so a new public header without an opening comment or a
new public type without a line fails from the first day. The size rule shows what
happens to a warning nobody must act on: it was outrun in two days. The full text of
the rule is R-3 in [chapter 9](09-rules-and-skills.md).
