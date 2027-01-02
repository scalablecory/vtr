---
paths:
  - "**/*.hpp"
  - "**/*.cpp"
  - "**/*.h"
  - "**/*.c"
---

# Source code

The invariants in `CLAUDE.md` (dependency direction, pay-for-use, ownership, freestanding,
failures are not timeouts, floating point) apply to every line here and are not repeated;
nor are `plan/rules.md`'s ("What implemented means": every resource failure handled, drops
counted) and `plan/rules-memory.md`'s (resource policies; the owner's directions on
frames, pools, arenas and limits), errors (`errors.md`), public headers (`headers.md`),
tests (`tests.md`), drivers (`drivers.md`) or protocols (`protocols.md`).

## Correctness rules reviews keep catching

Advice, but for the bullets that name their check.

- An optional member that falls back to an empty type gets an empty type of its own:
  two `[[no_unique_address]]` members of one empty type must have distinct addresses,
  so they cost bytes (hello_minimal's set grew 8 bytes reusing `not_metered`). An object
  only some images use is a function-local static, not an `inline` global, which can
  take a dynamic initializer even under `constinit` (+43 bytes).

- An overload set pairing a `T&&...` pack with an overload on a specific type constrains
  the pack to exclude that type, with a test proving which one is chosen: unconstrained,
  the pack binds the argument by rvalue reference and wins. The same holds for a
  forwarding converting constructor (`template <class S> any_stream(S&&)`): constrain it
  to exclude the class itself, or clang-20 reports a concept satisfaction that depends on
  itself.
- No `.value()` on `std::optional` or `std::expected` in library code: use `*` after
  checking `has_value()`, so a standard exception never stands in for a vtr kind
  (decision 0096 item 11). Ratcheted (`value-call`); a project type's own `value()`
  accessor carries `// NOLINT(value-call)` on its line.
- Generic over the I/O concepts (`io::datagram_socket`, `io::byte_stream`,
  `io::timer_service`), not over concrete backends.
- When inspecting a public intrusive callback list, identify the implementation before
  narrowing an arbitrary node. Inspect its public insertion APIs and preserve the
  dispatch of other valid node types.
- Memory is chosen by performance and determinism (decision 0205 item 6): the general
  heap where a size or lifetime is irregular or rare; a pool or arena where it is per
  request, per packet, per connection or hot. An interrupt handler never allocates.
- Coroutines on a per-request or per-packet path take a frame resource
  (`std::allocator_arg`, `coro/frame.hpp`) from the composition, or the README states the
  frames per operation and where they come from.
- What computes for longer than half a millisecond, or as long as its input is large, is cut
  into steps that a coroutine yields between (`crypto/pbkdf2.hpp`, `passwords/keeper.hpp`),
  not given to a background thread (the owner, 2026-12-29; the time is Claude's reading).
  Not checked.
- What may outlive its caller (a question that a second caller joined) is a coroutine or
  object of its own from the start. A wait is handed over whole, with its port, its ID and
  what is on its way, or not at all.
- A coroutine awaits each callee coroutine from one call site: Clang elides a callee's
  frame into its caller once per call site, so eight `co_await send_error(...)` calls cost
  eight copies of that frame. Funnel the cases into one await, and build the response in
  plain functions. A new await inside a coroutine likewise costs one copy per call site of
  that coroutine: at the first build, list the largest Clang frame of a program that
  selects the feature, not only of one that does not. `tools/frames/frames.py check` holds
  a component to its budgets (`http`'s `tests/frames.json`). GCC for a microcontroller
  keeps room for every `co_await` in the code, whether or not two are ever live together:
  a driver that reads several registers does it with one await in a loop, whose next step
  a plain function gives (`tmp117_thermometer.hpp`: 368 bytes, not 744). That is a small
  state machine, so only where many tasks hold the driver or memory is short.
- A feature added to a shared hot function behind `if constexpr` adds branches; it does
  not restructure the existing code, or a build without the feature changes too. Diff the
  unselected image's footprint before testing, on linux-gcc as well as Clang: GCC at
  `-Og` keeps small templates out of line, so a type the feature names in a return type
  reaches the symbols of programs without it. A hook only some handlers have is chosen
  with `if constexpr` in the caller, not a wrapper around the old path (a wrapper cost a
  program without the hook 66 to 90 bytes).
- A word is loaded with `__builtin_memcpy` in code that an image runs hot: `std::memcpy` is
  a call in a freestanding build. Code taken over from a prototype is counted again in
  every mode that the prototype was.
- A compile-time choice between two awaits is two statements under `if constexpr`, not an
  immediately invoked lambda that returns the awaitable, whose tables cost bytes for the
  branch never taken.
- No `&&`, `||`, `?:` or comma operand after a `co_await` in one full-expression, and no
  `co_await` beside `&&` or `||` in a loop condition: GCC 13 and 14 build the later
  operand's class-type objects before the await, even when it short-circuits. Await into a
  local first:
  `const bool shaken = co_await handshake_ended(ts); if (shaken && conn.alpn() == "h2")`.
  That includes `co_await (c ? x : y)`: call a plain function that returns the chosen
  operation and await its result. An `if` whose last operand is the await is correct; a
  `co_return` whose last operand is the await is not, nor a `?:` with one inside an `if`:
  GCC awaits it always (`research/gcc-coawait-operands.md`). Ratcheted (`await-operand`).
- No `co_await` as the range of a `for`: what the task holds lives as long as the loop on
  Linux, and ends before it on Windows. Bind the result first. Ratcheted
  (`await-operand`).
- Sequence, window and counter arithmetic is checked at the limit of its type (clamp
  cwnd; wrap sequence numbers through the comparison helpers).
- No argument of a call reads a state that another argument of the same call changes: their
  order is not fixed.
- What owns coroutines, operations or callbacks gets a table of its end before its code:
  who can still wait (a task, a detached coroutine), on what (a closed stream, an open
  one, a time), and what ends each. The callers of each function that frees are in it, found
  by grep: what the library does by itself is forgotten first. An answer that is a promise
  about later ("no more can come") gets a seeded search that holds it to that, and wakes who
  waits on it when it changes. For each call of the user's code: what runs already
  when it throws? For each member destroyed: who can still be woken, and what do they
  need? For each loop in a destructor: what ends it if a resumed coroutine starts anew?
  Each wait of a loop is a row too, with its own bound: a timer that a loop sets at the end
  of its turn bounds nothing while that turn waits for a send.
  And for each thing whose address a device, a list or a callback holds: a row for each
  object that it lies in, with what happens when that object goes first, and one for each
  core or thread that takes part, with what happens when that one ends first. Something of the
  library's that lies in a place borrowed from the caller (a task's own handle) has a row
  for each public call of that place's type, not only for its destruction. Beside it stands
  a table of silences: each way in which the program can stand still, for how long, and
  what says so. A line for something scarce has a row for what the others in it want: one
  that can't use it yet takes the wake of one that can. A bound on what a peer makes us hold
  counts memory (whole buffers), not bytes. The first case for a shared pool has as many
  silent peers, with one byte each, as it has buffers.
- Before the first line on a system call or flag that is new in the last two years: a
  search for its known faults and their repairs. Where a faulty version exists, a trial of
  its behaviour at the start decides, not its version number (`detail/flow_trial.hpp`).
- What a library changes for the whole process (a signal mask, a handler, the standard
  streams, `exit()`, `fork()`) has an answer to who inherits it: blocked signals made a
  job's child process deaf to Ctrl-C.
- Code that may destroy what is somebody's (an erase, a format, an overwritten file)
  begins with the list of all that permits it, and beside each line who else can bring
  about the same state. Every exception to a refusal is a line of its own. A fresh reader
  gets that list before the code.
- A diff that moves, restarts or removes a limit says what the old one also ended, and
  which work it bounded: who can start each walk over the things it counted, how often, and
  how many times one packet of the peer's buys it. What a peer has only claimed (a skipped
  number) buys no record and no credit. Grep for the outside tools that read it, too. A
  repair that removes a condition lists every state that passes now.
- Before a buffer goes or moves to another layer: the list of what it also did. Bytes that
  stay unread below turn a close into a reset (TCP), so who moves them says what a close
  does there, and one case of each end runs over a real TCP.
- Before deleting or refusing a type, check which aliases name it (`std::uint8_t` is
  `unsigned char`).
- A change to a stream, lease or completion contract that a wrapper observes (how a read
  hands its buffer back, when a read is begun) runs every dependent component's whole
  test set that wraps or includes the interface (`tools/check.py list --users NAME`),
  not only the tests the batch converted.

## Comments

A comment states what the code does now. When behaviour changes, fix the header comment,
the README and the matrix row in the same commit, and grep the callers' comments and the
README for the old statement. A comment that admits a coarse answer (a check that also
accepts more than it names) says what else can fall under it, or the answer is made exact.

Ratcheted by `tools/check.py lint` (`tools/lint/source_lint.py`): `history`,
`header-comment`, `type-comment`, `stranded-comment`. `source_lint.py --coverage`
reports public-function comment coverage per component.

A comment says what the code cannot: who owns and frees, what must outlive what, valid
states and ranges, units, what each failure means, which context may call it (core,
interrupt, coroutine), the reason for a choice that looks odd, and the specification
clause implemented (with the RFC number when the file implements more than one).

- Every public header opens with a comment: what it is, its contract, its sources.
- Every public class, struct, enum and concept with a body has a line saying what it is
  for.
- Every public function that is not a one-line accessor states its contract, or the
  header comment does and the declaration points to it. One whose name and types say it
  all needs none.
- Every data member that holds state across calls says what it holds and who changes it.
  Flags that combine get a line saying which combinations are legal.
- A table, constant or format that another file must match names that file, at both
  ends. A block copied from another component says "mirrored in `<path>`: change both"
  until it is extracted.
  Duplicated ownership logic inside one component also identifies its paired sources,
  through those comments or an upkeep entry naming their joint tests and extraction home.
- A comment does not name a review, a finding, a phase, a date or a branch, does not say
  what the code used to do, and does not promise future work. Those go in the commit
  message, the CHANGELOG or the plan. A decision number is allowed: it is the reason.
- Prose names a constant; it does not repeat the constant's value.
- When you insert a declaration, check that the comment above the insertion point still
  sits on its subject.
- Lines are at most 100 characters (`.clang-format`; `py_lint.py` for Python). After
  editing a comment, `tools/lint/rewrap.py FILE LINE` refills its paragraph (`--check
  FILE` lists the long ones); it rewraps docstrings, `#` and `//` blocks and Markdown.

## Names

Before naming a public type, run `tools/check.py list NAME`.

A name is as long as its reach. One letter is fine for a loop index, a symbol taken from
a cited formula or specification, and a local used within about ten lines. A parameter
in a public declaration, a data member, and a local still in use thirty lines on, or
across a `co_await`, gets a word. Within one function a letter means one thing. Do not
use `l`. Ratcheted in part (`short-name`).

## Outputs

Return results by value (`T`, `std::optional`, an outcome enum, `io::completion`);
failures are thrown, not returned (`errors.md`). Where an out-parameter is needed, name
it `out` or `out_<what>` (ratcheted for scalars: `out-name`); a buffer to fill is `out`.
A parameter that is not written is `const` (a pointer or reference to it, `const` too).
No `/* out */` marker at the declaration.

## Constants and limits

Advice.

- A literal with a physical meaning or more than six significant digits is a named
  constant with its unit and source (`constexpr double speed_of_light_m_per_s = ...; //
  CODATA 2018`).
- Config fields carry their unit in the name (`fast_seconds`, `timeout_ms`).
- A struct of several numbers is initialized with designated initializers.
- A limit is a named constant, and a value over it is refused with an error, not
  truncated. Where clamping is intended, the field's comment says so and gives the
  maximum. A default that fixes a unit (a scale, a page) is judged by its step as well as
  by its largest value.
- A buffer pool or other fixed size comes from a measured peak (the twin's and a real
  peer's), checked in a test, never from a formula with nothing behind it. A test or fuzz
  target whose bound holds a struct's size takes it from the struct.

## File and function size

The limits are in `plan/rules.md` ("Library obligations"). `tools/check.py lint` (the
`size` check of `tools/lint/source_lint.py`, scanner `tools/size/size_check.py`) fails on
a file or function over them that `tools/size/exceptions.json` does not list, or that grew
past its entry. The list holds the outliers at their size when the rule became a ratchet;
an entry goes when its file or function is split. Split along the seams; never add or
raise an entry.
