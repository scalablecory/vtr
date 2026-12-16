# web: where the generated router's time goes against hand-written dispatch (2026-12-16)

Index: ids `WRP-`. Subject: Phase 12d: `web`'s routing as fast as hand-written dispatch: where the time goes per request, and the changes ranked.

Scope: the analysis sub-item of phase 12d's "`web`'s routing as fast as hand-written
dispatch". `libraries/net/web` at main `1477fb7e`: `router.hpp`, `detail/match.hpp`,
`table.hpp`, `heads.hpp`, `invoke.hpp`, `respond.hpp`, `src/negotiate.cpp`,
`src/respond.cpp`, against the hand-written dispatcher in `benchmarks/web_bench.cpp` (the
research probe's 12 routes, 32 requests in turn). Analysis only: nothing in the library
changed; every change below was prototyped in a scratch copy of the library and measured
there.

## Method

- **Instructions per request** (callgrind; the load does not change them): a scratch
  driver includes `web_bench.cpp`, sends the 32 requests 1,000 times through one
  dispatcher, and subtracts a run that sends none. Both compilers at `-O2`, the library's
  `negotiate.cpp` and `respond.cpp` compiled into the driver with the same compiler, the
  other archives from linux-clang. The base reproduces the README: Clang 931 generated
  against 760 hand-written (README 928 against 760), GCC 927 against 718. Per function by
  `callgrind_annotate`; per request by sending one request 32,000 times.
- **Wall time**: `web_bench` built from each variant, pinned to one core
  (`taskset -c 5 ... --cpu 5 --repeat 5`), the variants alternated five times, the fastest
  kept. The 1-minute load was 2.5 to 5 (two build-heavy workers): these are relative
  numbers only, not for the README.
- **Code size**: the bytes of `vtr::web` text symbols in the driver binary (linked with
  `--gc-sections`, so unused functions are gone), and the `.text` of hello_web's
  `hello.cpp.o` compiled with linux-clang's command against each variant's headers.
  Neither is the image: no kvm-x86_64 or qemu-aarch64 image was built (WRP-8).
- **Equivalence**: the Accept prototype was checked against today's `match_accept` on two
  million random Accept values built from 25 pieces (types, `q=` weights, quotes,
  backslashes, OWS, commas, semicolons, case): no difference.

## Where the time goes

Clang 20 `-O2`, instructions per request averaged over the 32 requests (callgrind, self
cost by function; the dispatch frame's split is read from its assembly).

| Stage | Generated | Hand-written | What differs |
|---|---|---|---|
| The harness: `send`, the response set up and cleared, `main` | 141 | 137 | nothing: shared |
| Method read | 15: `method_id` (a `memcmp` per table method, 13.6), `standard_method` (1.4) | about 5, inline | an id for every request against one compare for GET |
| Target split on '?' | one `memchr` | one `memchr` | nothing |
| The '%' scan of the path | about 20: a second `memchr` call per request | none: the twin decodes no escape | a duty the twin skips |
| Field pass | 39: `read_fields`, a fold over the three predicate names, each `name_is` lowering byte by byte, with a repeat count | inline switch on the name's length, the same `name_is` | compiled only when a predicate reads a field (`if constexpr`), skipped when the request has none |
| Trie walk | about 150: `node<0>` 61, its literal fold 37 (an outlined lambda with a five-pointer closure), `node<1>` 27, `node<4>` 13, `node<5>` 9, a capture 3 | inline in one function | the literals are immediates (`"todos"` is one 4-byte and one 1-byte compare): the cost is call frames and closures, and one `memchr` call per segment |
| Predicates | 27.5 average: the Content-Type compare is 312 instructions per POST carrying JSON (`equal_without_case`, 19 per byte) | the same function, the same 312 | shared slowness |
| Accept | 225: `match_accept` 219.5, `accept_weight_of` 5.9; about 900 per call for `application/json`, one call per candidate route | 219.5: the twin calls `accept_weight` once per type too | shared slowness; the largest single cost on both sides (24% of the generated total) |
| Binding (u32 captures) | about 20: `take`, `invoke`, `charconv` | 40: `to_u32` 19, `find_first_not_of` 21 (a `memchr` per byte) | the generated side is cheaper |
| Response | 92: `use_text_head` 42, `write_text` 12, `write_status` 13, `refuse_method` 17, `refuse` 4, `reason_of` 5 | 39: `write_text` 12, `write_status` 13, `allow` 8, `reason_of` 5 | the prepared head is found by a loop over the table's eight heads, where 200 comes last |
| The dispatch frame | about 55 of `dispatch`'s 112: prologue and epilogue, zeroing the 160-byte `match_state`, building the sink | inside the twin's one function | structural |
| Total | 931 | 760 | 1.22 |

Per request the gap is smallest where binding dominates (`/todos/17`: 663 against 563)
and largest on the paths that go through the prepared-head loop and several node
functions to a refusal (`DELETE /`: 582 against 274; `OPTIONS /items`: 694 against 352).
The two requests whose Accept parse dominates cost 2,686 and 5,274 instructions generated,
2,403 and 4,993 hand-written: the parse, not the routing.

## What a hand-written router does that the generated one cannot

Nothing structural. The compiler sees every literal (each compare is against immediates),
the trie is the twin's nested ifs, and captures are checked once per node as the twin
checks digits once. What separates them is:

1. **Duties the twin skips.** Given the router's duties (the '%' scan, the 501 check for
   an unknown method, a prepared head for every status, a counter per refusal), the twin
   costs 902 instructions against the router's 931 (Clang, 1.03) and 853 against 927 (GCC,
   1.09). The README's 1.22 to 1.29 compares the router with a dispatcher that does less.
2. **The benchmark charges the router for prepared heads but not their payoff.** Choosing
   the head costs 42 instructions a request inside the timed region; what it saves
   (writing the status line and Content-Type at send time, 6.2% of a minimal round trip in
   `http`'s README) happens outside it.
3. **Call frames.** The twin is one function; the router is one function per trie node
   plus outlined fold lambdas. Forcing the lambdas inline (WRP-3) recovers most of it;
   forcing the node functions inline recovered 4 instructions (measured, not proposed).
4. **Order.** A hand-writer can test the most frequent path first; the router tests in
   declaration order. Not measured: the table's author already controls the order.

## The changes, ranked

Gains are instructions per request over the 32 (Clang / GCC), each change alone on main
unless noted, then together. Code is the `vtr::web` text in the bench binary (Clang /
GCC) and hello_web's `hello.cpp.o` `.text` (linux-clang).

| Id | Change | Instructions per request | Code, bench binary | hello.cpp.o | Risk |
|---|---|---|---|---|---|
| WRP-1 | Accept parsed once per request for every candidate | -139 / -94 | +191 / -83 B | +424 B | low to medium |
| WRP-2 | Case-blind compares a word at a time against lowercase constants | -45 / -44 | -976 / -23 B | -199 B | low |
| WRP-3 | The matcher's and binder's fold lambdas forced inline | -23 / -36 | -744 / -2,031 B | -284 B | low (compile time at 200 routes unmeasured) |
| WRP-4 | The router's heads ordered with the handlers' statuses first | -16 / -16 | 0 B | 0 B | none found |
| WRP-5 | A single-pass Accept scanner, on top of WRP-1 | -11 / -14 | +555 / +198 B | 0 B (its code is in `negotiate.cpp`) | low (checked as WRP-1) |
| all five | | 931 to 689 (-26%) / 927 to 715 (-23%) | -409 / -2,025 B | -62 B | |

hello.cpp.o is 453,012 bytes of `.text` at main; its column holds the router's
instantiation only, not `negotiate.cpp` (WRP-8 gives those sizes).

Wall time of all five (relative, load 2.5 to 5): Clang 117.7 to 94.0 ns a request (-20%),
GCC 140.0 to 115.0 (-18%). Against the twin given the same duties and the same library
(WRP-6), the router then takes 689 against 710 instructions (Clang, 0.97) and 715
against 708 (GCC, 1.01); in wall time 93.0 against 88.9 ns (1.05) and 115.8 against
102.7 (1.13). GCC's wall ratio is above its instruction ratio; why (branches, frames) was
not analyzed.

### WRP-1: Accept parsed once per candidate

Defect: `accept_weight_of` (`detail/match.hpp`) calls `match_accept` once per route of
an `accepts` group, and each call parses the whole field again; `error_page.cpp` does the
same for its two types. One call on `application/json` costs about 900 instructions: five
byte-at-a-time passes (`find_unquoted` for ',' and again for ';', `trim`, `is_token`
whose `std::string_view::find` falls back to `memchr` per punctuation byte, then
`equal_without_case` lowering both sides).

Change: `match_accepts(accept, types, count, out)` rates every candidate in one pass
(each element parsed once, then compared with each type); `choose` calls it once, on the
first candidate offered, for the group's types (a constant list per group);
`match_accept` becomes the one-type case and `error_page.cpp` uses two types; `tchar` by
a 256-entry table. Measured: the average -139 / -94; the three Accept requests 2,686 to
1,538, 5,274 to 2,699 and 1,960 to 1,205 instructions. The twin gains as much when it
calls the same function (760 to 621), so the ratio alone does not show it.

Risk: negotiation is RFC behaviour with a fuzz reference (`web_accept_fuzz`,
`fuzz/accept_reference.hpp`); the prototype matched today's function on two million
random values. GCC 14 ICEs (`tsubst`, `cp/pt.cc:16443`) on a fold lambda capturing a
reference to a `constexpr` object of a local class; the prototype's named struct avoids
it. Files: `negotiate.hpp`, `src/negotiate.cpp`, `detail/match.hpp`,
`src/error_page.cpp`, `tests/web_predicates_test.cpp`, the fuzz target and its reference
test, the README.

### WRP-2: Case-blind compares against constants, a word at a time

Defect: every case-blind compare lowers both sides a byte at a time, 19 instructions a
byte in `equal_without_case` (312 for one `application/json` Content-Type) and about 5 a
byte in `name_is` for field names, though one side is always a constant known while
compiling. A branch-free `lower` alone saved 4 (measured): the cost is the byte loop.

Change: a constant becomes its 8-byte words and a mask holding 0x20 in each letter's
byte; a compare is `(load | mask) == word` per word, the last word overlapping. Exact
for a lowercase constant: a letter position accepts only the letter and its capital.
Used by `read_fields` and the `content_type` predicate; the predicate values are
lowercased while compiling (`accepts<"Application/JSON">` must keep working). Measured
-45 / -44, and Clang's code 976 bytes smaller (the vectorized byte loops go). Files:
`detail/match.hpp`, `table.hpp` or `predicates.hpp` (the lowercased values).

### WRP-3: The fold lambdas inline

Defect: the matcher's folds (`node`'s literal edges, `choose`, `predicates_ok`,
`read_fields`) and `invoke`'s binding are immediately invoked lambdas; Clang outlines
the literal fold of the root node into a function taking a five-pointer closure built
on the stack for every request (37 instructions a request before any compare), and GCC
outlines more of them.

Change: `__attribute__((always_inline))` on those lambdas (accepted by both compilers on
a lambda's declarator). Measured -23 / -36, and smaller code on both: -744 and -2,031
bytes. Risk: the inlining is forced, so a table of 200 routes may grow and compile
slower; `benchmarks/compile_time.py` must be rerun at 10, 50 and 200 routes. Files:
`detail/match.hpp`, `detail/invoke.hpp`.

### WRP-4: The handlers' statuses first among the prepared heads

Defect: `use_text_head` (`src/respond.cpp`) walks the router's head list in the order
`head_code_set` adds them: the router's own (400, 404, 405, 500, 501), the predicates'
failures, then the handlers' (200 last). Every 200 walks the list: 54 instructions for
`GET /`.

Change: add the handlers' statuses first. Measured -16 / -16, no code. A switch generated
over the statuses inlined at each route (-19, +3.5 KB on Clang) and one over the route's
own result statuses with the loop as a fallback (-7 more on Clang, -16 on GCC, +1,010 /
+223 bytes) were also measured; neither is worth its bytes. Files: `router.hpp`.

### WRP-5: A single-pass Accept scanner

On top of WRP-1: one loop per element finds the slash, the end of the range and whether
both halves are tokens, with a tight loop over token bytes; parameters keep today's
parser. Measured -11 / -14 on the average (`application/json`: 1,538 to 1,216 for the
whole request), +555 / +198 bytes. Worth it only for a table where Accept negotiation is
the common path. Equivalence checked as WRP-1's.

### WRP-6: web_bench compares unequal work

Defect: the twin decodes no escape, sends no 501, counts nothing and builds its heads at
send time, so the README's ratio (1.25 provisional, 1.29 quiet) mostly measures those
duties: with them the twin is 1.03 / 1.09 of today's router in instructions. Change: a
second twin with the same duties (the prototype wraps the twin: the method check, the
'%' scan, a counter per refusal status, `use_text_head` over the same heads), or time
the head's serialization in both; and add the requests the benchmark lacks (a query
predicate, a Host predicate, repeated Accept fields), whose passes (`read_query`,
`host_without_port`) are not measured at all today. Files: `benchmarks/web_bench.cpp`,
the README's Benchmarks.

### WRP-7: Smaller items, measured or estimated, not proposed

- A lazy '%' scan (the path searched only when a literal misses or a text capture
  binds): +24 instructions, worse, because a 404 misses every literal. Rejected.
- `always_inline` on the node functions themselves: -4. Rejected.
- A branch-free `lower`: -4 Clang, +6 GCC; WRP-2 supersedes it.
- `method_id` as a switch on length and one word compare: estimated at most -8, not
  prototyped.
- Not zeroing the 160-byte `match_state`'s capture and field arrays: estimated at most
  -15; `std::string_view` zeroes itself, so it needs raw storage and a proof that nothing
  reads a slot not written. Not prototyped.
- A switch on segment length at a node with many literal edges: the root's four cost 6
  instructions each per miss; estimated at most -10 here. Not prototyped.

### WRP-8: Not measured

- hello_web's images: the code costs above come from the bench binary and a hosted
  `hello.cpp.o`. Each change that lands measures kvm-x86_64 and qemu-aarch64 with
  `footprint.py diff --symbols`, both before and after.
- `negotiate.cpp`'s own size in an image: `match_accepts` (2,267 bytes, 2,822 with WRP-5)
  replaces `match_accept` (2,500), and `accept_weights_of` grows from 406 to 796 (bench
  binary, Clang).
- The query pass and the Host predicate (WRP-6).
- Wall time on a quiet machine: every wall number here is at load 2.5 to 5.
