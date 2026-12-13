# 13. Four follow-up questions from the owner

Asked after the first twelve chapters were written:

1. Are patterns applied consistently in code? (13.1; more evidence for AW-25)
2. What about every library having its public signatures in `foo.hpp` and, where there
   is implementation, putting it in `detail/`: would that let an agent working on
   library X use library Y without reading Y's implementation? (13.2; AW-42)
3. Is a marker such as `/* out */` used where a function writes through a reference?
   (13.3; AW-43)
4. Are variables named efficiently? One-letter names can be fine and can quickly stop
   being fine. (13.4; AW-44)

All four were measured for this chapter. The scripts are heuristics over the 98
components under `libraries/` and `hal/`; section 13.5 gives their error.

## 13.1 Are patterns applied consistently?

**Short answer.** The patterns a tool creates or checks are applied in every
component. The patterns of API design, which only a skill sentence or a neighbour's
example carries, are applied in a fifth to a half. The tree is consistent in shape
and inconsistent in idiom.

| Pattern | Components following it | What carries it |
|---|---|---|
| Built by `vtr_library` | 98 of 98 | the only way to register a component |
| `README.md` and `CHANGELOG.md`, versions agreeing | 98 of 98 | `check_release.py` |
| `tests/`, `benchmarks/`, `examples/` present | 98 of 98 each | `check_release.py` |
| `#pragma once` in every header | 98 of 98 | every neighbour does it (whether a lint also checks it was not looked up) |
| Dependency direction by kind | 98 of 98 | `check-deps` |
| snake_case type names | all but `wide::UInt` | decision 0002 and every neighbour |
| Include directory named for the component | 92 of 98 | nothing; the six are early libraries (`async-io` is `vtr/io`, `netstack` is `vtr/net`) |
| Test file named for the component | 68; another 20 by subject (`aead_test.cpp`); 10 are `test.cpp` | nothing |
| A header named for the component | 47 of 98 | nothing |
| Own `error` enum with a `result<T>` alias | 10 of the 26 that define an `error` enum | nothing; `CLAUDE.md` says only "errors use `std::expected`" |
| `valid()` beside a config struct | 8 of the 34 with a config struct | nothing |
| Statistics read by `stats()` | 32; one `statistics()`; three more shapes ([chapter 6](06-anti-patterns.md), AW-25) | nothing |
| Protocol core is sans-I/O | 5 protocol libraries; 4 are coroutine templates; 1 mixed ([chapter 5](05-separation-of-concerns.md), AW-20) | one line in the skill, written after the four |
| Bodies split from declarations (`detail/` or `src/`) | 18 of 98 (section 13.2) | nothing |
| Register access through typed fields | one of four styles in `hal` ([notes 6](areas/06-platform-hal.md)) | nothing |
| README section set | 69 distinct headings over 98 READMEs | the skill's template, which its exemplars don't follow |

Three things to take from the table.

**The dividing line is whether something outside the author carries the pattern.**
A pattern holds everywhere when a tool creates or checks it, or when it was in place
before the second component was written, so that every neighbour shows it. "A
component has a CHANGELOG" and "a config has a `valid()`" are equally easy to follow.
One is at 98 of 98 and the other at 8 of 34. This is the same result as chapters 7
and 8 from a third direction.

**Inconsistency follows the calendar.** The exceptions are mostly the earliest
libraries (the six include-path mismatches, the four coroutine-template protocols)
and the latest batch written in parallel (the ten libraries whose test file is a
bare `test.cpp`). A pattern settles after the first few components
are written, and nothing goes back.

**Within a family, patterns are consistent; across families they are not.** The four
storage libraries agree with each other, and so do the eleven audio libraries and
the sans-I/O protocols. An agent that learned from `ntp` is well prepared for `quic`
and badly prepared for `dhcp`. Since the skill names `dhcp` as the library to copy,
new work inherits the older idiom.

*Recommendation.* That of AW-25, sharpened by the numbers. Choose the eight or so
idioms worth standardizing (error and result, config and `valid()`, `stats()`,
sans-I/O, the header split, register access, test and fixture names, README
sections). Write each once, in its home: the conventions table of the skill or the
scoped rule file for that kind of code (C2, C4). Make one exemplar per component kind
follow all of them (C4). Check the three a text scan can check: test file name, README
headings, `valid()` beside a config (B18). Convert existing components when they are
next opened, except the cheap renames (D12).

## 13.2 Signatures in `foo.hpp`, implementation in `detail/`

**AW-42. Half of the public header text is implementation, and 18 of 98 components
separate it (high for the largest headers, medium elsewhere).**

### What the tree looks like today

| Measure | Result |
|---|---|
| Non-blank lines in public headers (363 files, outside `detail/`) | 90,168 |
| Of those, lines inside function bodies | 47,520 (53%) |
| Components whose public headers are 40% bodies or more | 78 of 98 |
| Public headers of 300 lines or more | 89; in 70 of them bodies are half or more |
| Components with a `detail/` directory | 7 (21 files, 3,601 lines) |
| Components with `src/*.cpp` | 16 (79 files, 22,882 lines) |
| Components with neither: every body is in a public header | 80 |

The extremes show what the proposal changes:

| Header | Non-blank lines | In bodies | Where the bodies are |
|---|---|---|---|
| `http2/connection.hpp` | 305 | 2% | `src/` |
| `quic/connection.hpp` | 671 | 4% | `src/` |
| `netstack/stack.hpp` | 1,564 | 9% | `src/` |
| `tcp/tcp.hpp` | 1,052 | 19% | `src/` |
| `http/server.hpp` (a template) | 551 | 38% | `detail/` |
| `tls/client.hpp` | 776 | 72% | in the header |
| `mdns/responder.hpp` | 1,602 | 70% | in the header |
| `xhci/xhci.hpp` | 1,668 | 74% | in the header |
| `fat/fat.hpp` | 1,722 | 77% | in the header |
| `exfat/exfat.hpp` | 1,969 | 77% | in the header |

So the owner's proposal is already the practice in the best-regarded headers in the
tree, and it is absent from four fifths of the components.

### Do agents read a neighbour's implementation today?

From the transcripts of the 94 past sessions that edited a component, counting reads
of `.hpp` and `.cpp` files in components that session did **not** edit:

| What was read in another component | Reads | Text returned |
|---|---|---|
| Public headers | 1,090 | 2.8 MB |
| `src/` files | 65 | 0.2 MB |
| `detail/` headers | 6 | 2 KB |
| Tests | 244 | 0.5 MB |

Agents using a component they are not editing read its headers and rarely its
sources: 65 reads of another component's `src/` against 1,090 of its headers. That is
consistent with the owner's hypothesis. It is not proof: only 16 components have a
`src/`, the comparison is not normalized for that, and section 13.5 explains why
foreign reads are under-counted. Where the bodies are in the header, an agent has no
choice, and half of what it reads is implementation.

Two cautions on size. The saving on these reads is bounded by the body share, so at
most about 1.5 MB over 94 sessions, which is a few thousand tokens a session: real,
not large. And agents already read in windows (about 2.6 KB per read), so they are
not reading whole 1,700-line headers. The larger gain is elsewhere:

- **The declaration list becomes the index.** In a header that is 75% bodies, the
  public functions are spread over 1,700 lines and an agent finds them by grep, one
  at a time. In a declaration-only header they fit in one or two reads, in order, with
  their comments. This addresses AW-9 (the contract is at the top and agents read the
  middle) better than any comment rule.
- **Reads within the component being edited** are three times the foreign ones
  (3,497 header reads, 9.6 MB). An agent changing one function of `xhci` would open one
  `detail/` file of a few hundred lines instead of windows of one large file.
- **It removes the largest files.** Four of the five largest headers in the tree are
  header-only class templates with inline bodies (AW-19).

### My assessment

Adopt it, with four conditions. Without them it costs more than it saves.

**1. The declaration must carry the contract, or the split makes things worse.** A
declaration with no comment sends the agent to the body, and now the body is in a
second file. Today 48% of multi-line public functions and 37% of types have a comment
([chapter 2](02-measurements.md), 2.2). So the split and the comment rule of chapter 9
(R-3) are one piece of work: when a header is split, each declaration left behind
gets its contract. A split done as a mechanical move alone produces two files to read
instead of one.

**2. Not every library; headers past a threshold.** A 150-line header of small inline
functions gains nothing from a second file and a hop. The measurements suggest the
rule: a public header of more than about 400 lines in which bodies are more than
half is split. That is at most 70 headers today (the count at 300 lines), not 363.
One-line accessors, `constexpr` helpers and trivial operators stay in the class, where
the body is its own documentation. This threshold is separate from the existing limit
of 1,000 lines on any source file, which stays.

**3. Non-template code goes to `src/*.cpp`, not to a `detail/` header.** A `.cpp` gives
the same separation and also hides the implementation's includes and compiles once.
`detail/*.hpp` is for what must be visible to the compiler: templates, `constexpr`,
and inline hot paths. Several of the large header-only components are templates over
a bus or socket type only in part; their non-template half (parsers, tables, name
handling) belongs in `src/`, where it also becomes testable and fuzzable alone
(`mdns` is the case in point, [notes 3](areas/03-net-app.md)).

**4. Keep the convention the tree already has.** `http` does it as
`include/vtr/http/server.hpp` (declarations, grouped under comments that name the file
holding each group's bodies, with the `detail/` includes at the end) and
`include/vtr/http/detail/server_*.hpp`. Use that shape, not a new one. Two things to
settle as part of the rule:

- `detail` currently means two things: the directory `detail/` holds "bodies of the
  public API" in `http`, and `namespace detail` (in 54 components) means "internal
  types, do not use". Keep both meanings and keep them apart: a file under `detail/`
  says in its opening comment whether it holds bodies of a public header or internal
  types, and a public class never lives in `namespace detail` (AW-23).
- Another component never includes a `detail/` header. `check-deps` should refuse it
  (B8).

What the split cannot do in this project: hide state. With no heap and strict
pay-for-use there is no pimpl, so private data members stay in the public header.
Put them last under `private:` with the comment per member that chapter 4 asks for.
The repeated `template <...> auto client<S, T>::f()` prefix on out-of-class
definitions is verbose, and a mismatch is a compile error, so it does not drift.

### A cheaper step that covers every library at once

The split is real refactoring of published headers: one component at a time, gates
run, weeks of upkeep. Most of its benefit to a *user* of a library is available
immediately from a tool: **an outline command** that prints a header's declarations
with their comments and elides the bodies.

    tools/check.py outline tls            # every public declaration, bodies as { ... }
    tools/check.py outline tls client     # one header

It is generated on demand, so it cannot go stale, which a hand-written synopsis at
the top of the file would (the failure this review found everywhere a hand-kept copy
exists). It works for all 98 components on the day it lands. It also makes missing
contracts visible: an outline with bare signatures is a to-do list for the comment
rule. The body detection used for the table above is a 40-line brace heuristic and is
good enough to measure with; a real tool should take the declarations from the
compiler (clang's AST, or clangd's document symbols).

### Recommendation

| Step | What | Item | Size |
|---|---|---|---|
| 1 | `tools/check.py outline`; name it in `CLAUDE.md`'s lookups and in `vtr-worker.md` as the way to learn a library you are not changing | C13 | M |
| 2 | State the rule once, in the scoped header rule `headers.md`: declarations and contracts in the public header; non-template bodies in `src/`; template bodies in `detail/`; threshold of about 400 lines and half bodies; `http/server.hpp` as the exemplar | C2 | S |
| 3 | Ratchet it: record each public header's size and body share today; a header over the threshold that is not on the list fails `lint`, and a listed one may not grow | B14 | S |
| 4 | `check-deps` refuses an include of another component's `detail/` | B8 | S |
| 5 | Split the listed headers as upkeep, largest first (`exfat` and `fat` with their shared cache, then `xhci`, `mdns`, `http/pipeline`, `virtio/net`, `lan95xx`, `dhcp`, `tls/client`), each with its contracts written in the same change | D3, D7 | L, one component per session |

Steps 1 to 4 give most of the value and change no library code. Step 5 is the same
work as the header splits already listed in `plan/upkeep.md`; this rule says how each
is to be done. `netstack/stack.hpp` is not on this list: it is already 9% bodies, and
its problem is the size of one class (AW-19).

## 13.3 Marking output parameters (`/* out */`)

**AW-43. Output parameters have two spellings, no naming rule and no const check
(low).**

The question: is a marker such as `/* out */` used where a function writes through a
reference, so that the direction is visible without the function's comment?

**It is not used: zero occurrences.** What the public headers do instead (regex
counts, approximate):

| Way of returning a result | Count |
|---|---|
| By value: `std::expected`, a `result` alias or `std::optional` return | about 940 declarations |
| A buffer to fill, a writable byte span named `out` | 135 of about 236 such parameters |
| A non-const reference named `out` or `out_*` | 34 |
| A pointer out-parameter (`T* out`, `bool* ok` and similar) | about 42 |
| Other non-const reference parameters | about 1,700, nearly all objects the function works through (`reader& r`, `writer& w`, `report&`, `lease&`, a pool, a stack, forwarded callables), not outputs |

So outputs are mostly returned, and where they are not, the name `out` already says
what the marker would. A marker at the declaration adds little: it sits on the same
line as the name. The gaps are three:

- **The call site.** `digits(s, at, n, v)` does not show that `v` is written. This is
  where a reader lacks the declaration, and where a marker would actually inform.
- **Two spellings.** Pointer outs show `&v` at the call and reference outs do not;
  the tree has both, with no rule for which.
- **Other names.** About four in ten writable byte spans are not named `out` (`r`,
  `s`, `b`, `mem`, `storage`, `scratch`); some of those are working memory, not
  outputs, and the name does not say which.

*Recommendation.* Prefer what a tool can check over a comment that can be wrong, which
is this review's recurring result. The rule is the "Outputs" paragraph of the code
rule (R-3 in [chapter 9](09-rules-and-skills.md); C3):

1. Return outputs by value. Keep that as the stated default.
2. Where an out-parameter is needed, name it `out` or `out_<what>`, and name a buffer
   to fill `out`. This is the existing majority habit made a rule. A reference is the
   spelling for new code; the 42 pointer outs are converted when their file is next
   opened.
3. Const-correctness is what makes a missing `const` mean "written". `.clang-tidy`
   enables eight checks today, and no const check is among them. Enable
   `readability-non-const-parameter` (and consider `misc-const-correctness`): that
   gives the guarantee a marker only asserts. How many warnings it raises today was
   not measured, so it starts as a ratchet (B15, with a text scan for the `out`
   names).
4. Do not require `/* out */` at declarations. At a call site it is harmless and
   optional; a rule requiring it would add several hundred unchecked comments.

## 13.4 Are variables named efficiently?

**AW-44. One-letter names are the house style, and about one in ten outlives its
usefulness (medium).**

The question: one-letter names can be fine and can quickly stop being fine. Where is
this tree?

**Short answer.** One-letter names are the house style for locals, and most uses are
the fine kind: short-lived, one meaning. About one in ten is not, and those sit in
the largest files. Nothing states a rule: decision 0002 covers the case of names, not
their length, and `.clang-tidy` has no identifier check.

Counts for non-test code (a regex survey; section 13.5 gives its error):

| Kind | One-letter names | How long they stay in use |
|---|---|---|
| Loop variables | about 1,800 (half are `i`) | 95% for 10 lines or fewer |
| Other locals | about 5,300 (`r`, `s`, `n`, `c`, `t`, `e`, `p`, `v` lead) | 74% for 10 lines or fewer; 16% for 11 to 30; **10% (about 540) for more than 30** |
| Parameters of declarations without a body | about 670 (`s`, `w`, `n`, `p`, `r`, `h`) | the declaration is all a caller reads |
| Two-letter locals | about 2,000 (`id`, `st`, `ok`, `at`, `lo`, `hi`) | 78% for 10 lines or fewer |

Test code has the same shape (77% of one-letter locals live 10 lines or fewer).

Where it stops being fine, with examples read for this section:

- **One letter, several meanings in one file.** In 33 files a single letter is
  declared with three or more different types. `exfat.hpp` uses `n` for a `name16`, a
  `std::byte*`, and 8-, 32- and 64-bit counts; `nvme.hpp` uses `c` for capabilities,
  a command, a completion entry and the controller identity; `xhci.hpp` uses `r` for
  a ring index and, seven lines later, a `trb*`, and `c` for a context pointer and
  then a cycle bit. Nine files use 15 or more different one-letter names.
- **Long lives.** `exfat.hpp`, `xhci.hpp`, `quic/src/send.cpp`, `fat.hpp` and
  `quic/src/connection.cpp` have the most one-letter names in use over more than 30
  lines (16 to 28 each; the figure includes parameters, which the survey over-measures
  in headers, so the two `.cpp` counts are the firmer ones). They are among the
  largest files in the tree (AW-19).
- **One-letter members.** `v6v().s`, `t.p`, `s.tx`: a member name is read far from its
  declaration by definition.
- **`l`.** 155 locals are named `l` (usually a `level` or a length), which reads as
  `1` in `lvl(l)` and `spaces_[lvl(l)]`.
- **One-letter parameters in public declarations.** `bool digits(std::string_view s,
  std::size_t at, std::size_t n, unsigned& out)`: `out` tells the caller something;
  `s`, `at` and `n` leave it to the comment.

Why this matters more for an agent than for a person: an agent reads a window of a
file, so a name declared sixty lines above the window arrives with no meaning; a
one-letter name cannot be searched for; and an agent infers the local convention from
what it sees, so `s` begets `s`.

Where it is right and should stay: loop indices; mathematics that follows a cited
formula (`fmath`, `linalg`, `wide`, the curve arithmetic in `crypto`), where `r`, `s`,
`k` are the specification's own names and renaming them would hide the
correspondence; and a value used within a few lines of its declaration.

*Recommendation.* A rule by reach, not by length. It is the "Names" paragraph of the
code rule (R-3 in [chapter 9](09-rules-and-skills.md); C3):

> A name is as long as its reach. One letter is fine for a loop index, for a symbol
> taken from a cited formula or specification, and for a local used within about ten
> lines. A parameter in a public declaration, a data member, and a local that is still
> in use thirty lines on, or across a `co_await`, gets a word. Within one function a
> letter means one thing. Do not use `l`.

What can be checked: clang-tidy's `readability-identifier-length` can require longer
names for parameters and members while exempting loop counters and a list of allowed
names; a text scan like this section's can report a one-letter local in use past
thirty lines. Both start as ratchets, since the backlog is several hundred names
(B15). There is no separate renaming pass: the header splits (D3, D7) shorten many of
the long lives on their own, so the names in a file are fixed in the same change as
its split, and the ratchet holds everything else where it is.

## 13.5 Method and error

- **Names**: declarations are found by regular expression and a local's life is the
  distance from its declaration to its last mention before the enclosing block
  closes. Shadowing by an inner block of the same name lengthens a life; the survey
  cannot tell a formula's symbol from an arbitrary abbreviation. Lives of parameters
  were measured and are not reported: a parameter of an inline one-line function was
  often matched to the enclosing class. Treat the shares as within a few points and
  the absolute counts as approximate.

- **Body share**: a brace-depth scan that treats a `{` following a parameter list (or
  a lambda introducer) as a function body and counts non-blank, non-comment lines
  inside it. It over-counts where an aggregate initializer follows a call, and
  under-counts bodies of functions whose signature ends in an unusual trailing clause.
  It was not checked by hand line by line. The extremes agree with what the area
  reviewers reported independently (`quic`, `http2`, `tcp` and `stack` keep bodies in
  `src/`; `fat`, `exfat`, `xhci` and the mdns responder are single class templates
  with inline bodies), so the ordering is sound; treat each percentage as approximate.
- **Pattern counts**: regular expressions over each component's headers. "Defines an
  `error` enum" misses components that use another library's error type on purpose,
  so 26 is a floor on "has an error type" and the 10 of 26 is the meaningful ratio.
- **Foreign reads**: a read counts as foreign when the session edited no file of that
  component. A long lead session edits many components, so foreign reads are
  under-counted and reads of "own" components over-counted. `sed -n`, `cat` and `head`
  of source files were counted with the Read tool.
