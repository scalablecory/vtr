---
paths:
  - "**/*.hpp"
  - "**/*.cpp"
  - "**/*.h"
  - "**/*.c"
---

# Source code

The invariants in `CLAUDE.md` (dependency direction, pay-for-use, ownership, freestanding,
failures are not timeouts, floating point) apply to every line here and are not repeated.
Public headers have their own rule file (`headers.md`), tests theirs (`tests.md`), drivers
theirs (`drivers.md`), protocols theirs (`protocols.md`).

## Correctness rules reviews keep catching

Advice, but for the bullet that names its check: fresh reviews found these (2026-12-09
and since).

- An overload set pairing a `T&&...` pack with an overload on a specific type constrains
  the pack to exclude that type, with a test proving which one is chosen: unconstrained,
  the pack binds the argument by rvalue reference and wins (`web::run` and
  `web::https`, 2026-12-14). The same holds for a forwarding converting constructor
  (`template <class S> any_stream(S&&)`): constrain it to exclude the class itself, or
  clang-20 reports a concept satisfaction that depends on itself (decision 0106's probe).

- No allocation or hosted static initialization in portable code.
- Errors follow decision 0096, as `errors.md` in this directory says: a failure throws a
  `vtr/core/failure.hpp` kind through `vtr::raise`; outcomes, line-rate input, waitable
  exhaustion and cancellation stay values; no `co_await` in a handler.
- No `.value()` on `std::optional` or `std::expected` in library code: use `*` after
  checking `has_value()`, so a standard exception never stands in for a vtr kind
  (decision 0096 item 11). Ratcheted by `tools/check.py lint` (`value-call`); the scan
  has no types, so a project type's own `value()` accessor carries
  `// NOLINT(value-call)` on its line.
- Generic over the I/O concepts (`io::datagram_socket`, `io::byte_stream`,
  `io::timer_service`), not over concrete backends.
- Anything that holds a buffer across `co_await` owns it (a lease); it does not borrow it.
- A retry loop that "returns nullopt on timeout or error" and then loops is a spin: it
  suspends on the error too. Drops are counted.
- Another core cancels a timer through a cancel source or a posted message, never by
  disarming it (decision 0093).
- Coroutines on a per-request or per-packet path take a frame resource
  (`std::allocator_arg`, `coro/frame.hpp`) from the composition, or the README states the
  frames per operation and where they come from.
- A coroutine awaits each callee coroutine from one call site. Clang elides a callee's
  frame into its caller once per call site, so eight `co_await send_error(...)` calls
  cost eight copies of that frame. Funnel the cases into one await, and build the
  response in plain functions. A frame holds no byte buffer or large table (the owner);
  `tools/frames/frames.py check` holds a component to its budgets (`http`'s
  `tests/frames.json`).
- A compile-time choice between two awaits is two statements under `if constexpr`, not an
  immediately invoked lambda that returns the awaitable: the lambda cost `web`'s
  `pull_body` 68 bytes in tables that never take the other branch.
- No `&&`, `||`, `?:` or comma operand after a `co_await` in one full-expression, and no
  `co_await` beside `&&` or `||` in a loop condition: GCC 13 and 14 build the later
  operand's class-type objects (a `string_view`, a by-value argument) before the await,
  even when it short-circuits, and a loop condition awaits every operand. Await into a
  local first: `const bool shaken = co_await handshake_ended(ts); if (shaken &&
  conn.alpn() == "h2")`. An `if` whose last operand is the await is correct. Repro and
  the sites: `research/gcc-coawait-operands.md`. Ratcheted by `tools/check.py lint`
  (`await-operand`).
- Sequence, window and counter arithmetic is checked at the limit of its type (clamp
  cwnd; wrap sequence numbers through the comparison helpers).

## Comments

A comment states what the code does now. When behaviour changes, fix the header
comment, the README and the matrix row in the same commit.

Ratcheted by `tools/check.py lint` (`tools/lint/source_lint.py`, backlog in
`tools/lint/ratchet.json`): `history` (a review id, phase or project date in a comment or
test name), `header-comment` and `type-comment` (the first two bullets below, for public
headers), `stranded-comment` (a function's comment left above a type, alias or concept:
its verb names an uncommented function declared just below). The rest is advice; review
is the guard. `source_lint.py --coverage` reports public-function comment coverage per
component.

A comment says what the code cannot: who owns and frees, what must outlive what, valid
states and ranges, units, what each failure means, which context may call it (core,
interrupt, coroutine), the reason for a choice that looks odd, and the specification
clause implemented (with the RFC number when the file implements more than one).

- Every public header opens with a comment: what it is, its contract, its sources.
- Every public class, struct, enum and concept with a body has a line saying what it is
  for.
- Every public function that is not a one-line accessor states its contract, or the
  header comment does and the declaration points to it. Not every function needs a
  comment: one whose name and types say it all needs none.
- Every data member that holds state across calls says what it holds and who changes it.
  Flags that combine get a line saying which combinations are legal.
- A table, constant or format that another file must match names that file, at both
  ends. A block copied from another component says "mirrored in `<path>`: change both"
  until it is extracted.
- A comment does not name a review, a finding, a phase, a date or a branch, does not say
  what the code used to do, and does not promise future work. Those go in the commit
  message, the CHANGELOG or the plan. A decision number is allowed: it is the reason.
- Prose names a constant; it does not repeat the constant's value.
- When you insert a declaration, check that the comment above the insertion point still
  sits on its subject.
- When behaviour changes, grep the callers' comments and the README for the old
  statement.
- Lines are at most 100 characters (`.clang-format`'s ColumnLimit; `py_lint.py` holds
  Python to the same). After editing a comment, `tools/lint/rewrap.py FILE LINE` refills
  its paragraph to the limit (`--check FILE` lists the long ones), rather than rounds of
  hand edits and lint; it rewraps docstrings, `#` and `//` blocks and Markdown.

## Names

Before naming a public type, run `tools/check.py list NAME`.

Ratcheted in part (`short-name`): a one-letter parameter of a public function (operators
exempt), a one-letter data member, a one-letter local in use more than 30 lines after
its declaration (loop variables exempt), and `l` anywhere. The rest is advice.

A name is as long as its reach. One letter is fine for a loop index, for a
symbol taken from a cited formula or specification, and for a local used within about
ten lines. A parameter in a public declaration, a data member, and a local still in use
thirty lines on, or across a `co_await`, gets a word. Within one function a letter means
one thing. Do not use `l`.

## Outputs

Ratcheted in part (`out-name`): a public function's non-const reference or pointer to a
scalar is named `out` or `out_<what>`. The rest is advice.

Return results by value (`T`, `std::optional`, an outcome enum, `io::completion`);
failures are thrown, not returned (decision 0096 item 12; `errors.md`). Where an
out-parameter is needed, name it `out` or `out_<what>`; a buffer to fill is `out`. A
parameter that is not written is `const` (a pointer or reference to it, `const` too).
No `/* out */` marker at the declaration: the name says it.

## Constants and limits

Advice.

- A literal with a physical meaning or more than six significant digits is a named
  constant with its unit and source (`constexpr double speed_of_light_m_per_s = ...; //
  CODATA 2018`).
- Config fields carry their unit in the name (`fast_seconds`, `timeout_ms`).
- A struct of several numbers is initialized with designated initializers.
- A limit is a named constant, and a value over it is refused with an error, not
  truncated. Where clamping is intended, the field's comment says so and gives the
  maximum.

## File and function size

The rule is in `plan/rules.md` ("Library obligations"); `tools/check.py lint` fails on a
file or function over it that `tools/size/exceptions.json` does not list, or that grew
past its entry (ratcheted). Split along the file's seams; never add or raise an entry.
