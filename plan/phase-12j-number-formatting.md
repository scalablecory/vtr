# Phase 12j: Compile-time formats on faster number writers

*Milestone numbers below are the ones before 2026-12-28:
[old and new](done/README.md#the-milestones-old-numbers).*

Added on 2026-12-23. The owner's words that day: "Have a background agent review the
repo at C:\dev\simd-charconv. I had another agent (codex) develop it. i'm interested in
bringing its code into this repo. Create a phase doc for integrating it". Then, told what
each of its formats costs: "rather than simd, perhaps it can be kept to just a scalar
version. and it also shouldn't include every possible plan for the format, but rather a
very specific plan that is bound to the format (constexpr parsing) and then to the inputs
(compile-time binding). it's hard to imagine so much space taken for each format."

Later that day: "i'm still very interested in decoupling each 'chunk' of the format. most
formatters of variable-length data essentially have multiple dependent chunks, based on
the previous chunk's length. i'd like a version of this to perform a quick pre-check of
calculating the lengths needed for each chunk, and then dispatching each chunk's
formatting free of dependency from the original chunk. and as part of this, recognizing
when there are multiple numbers being formatted and using a special converter that formts
two numbers at once, writing directly to the output buffer based on the precomputed
lengths. i'm super interested in instruction dependency chains on both the CPU side and
the compiler side. i imagine the compiler should be able to interleave many chunks
computations in a way that will allow for lots if ILP to further help the CPU side. we
would need a clear experiment showing this works, due to the complexity, but i feel like
with constexpr and templates we should be able to make this very doable for the compiler."

Claude's reading: compile-time formats are wanted, small and written anew, with every
length known before any digit is written, if an experiment shows the gain. The first
request said "just a scalar version"; the two-number converter is the later wish. It uses
the vector registers every x86-64 has (SSE2), with a scalar fallback, and nothing is
chosen at run time. The design, scope and order are Claude's proposal. On 2026-12-23 the
owner accepted about 0.45 KB of code for each further format, and milestone M6 (their
"yes push", to a question that named both).

**What vtr's users get:** one line in place of a run of `put` calls, checked by the
compiler against its arguments, 1.6 to 4 times faster than those calls (four `u32`
fields) for two to three times their code:

```cpp
charconv::format_to<"  up {}:{:02}:{:02}  requests {}">(out, hours, minutes, seconds, n);
```

**Reached when** that formatter is in `vtr::charconv` within its size budget, the status
line and the time page are written with it, `format_integer` and `format_fixed` have
item 1's go or no-go carried out, no simd-charconv name, file or macro is in the tree,
and the closing review has nothing open.

## Design

**Parse, then bind.** The format is a template argument. A constant evaluation turns it
into one array: for each field, the literal text before it and its spec. Each field is
then bound to its argument's type, which picks one writer. No other plan is generated,
nothing is chosen at run time, and no table is kept per format.

**Lengths, then positions, then writes.** A number's length comes from its bit width and a
32-entry table, with no loop and no branch. The lengths and the literals give every
field's position and the exact total. Each write then depends on its own value and
position only, not on the write before it.

**One room check.** The exact total is compared with the buffer once, before anything is
written. No largest size, temporary or second count is needed.

**Two numbers at once.** One shared writer converts two numbers side by side in SSE2 and
stores each at its own position; a second writer takes the odd field. They are out of
line and shared by every format, so a format's own code is its lengths, literals and
calls. Without SSE2 the pair is two scalar conversions; NEON is an option to measure.

**The exact buffer.** A writer stores ten bytes whatever the length, and the next pieces
overwrite the excess. So the end of the text would need slack after it. Instead the
writer is given the buffer's end, and goes through a local copy when fewer than ten bytes
are left. That costs about 8 cycles a line and 45 to 60 bytes a format, and the caller
needs no slack.

### The experiment so far

`"GET status={}, bytes={}, us={}, id={}\n"`, four `u32`, `-O2`. Cycles, instructions per
cycle (IPC) and mispredictions are the core's own counters, read through Linux perf in
WSL2 on the 5950X, for mixed lengths; best of 60, load about 3.5. Bytes are the first
format, then each further four-field one. "Inlined" copies the writers into each format.

| Variant | Clang 20: cycles, IPC | GCC 14: cycles, IPC | Clang bytes | GCC bytes |
|---|---|---|---|---|
| Digit loop, shared (the earlier design) | 202, 1.69 | 303, 2.53 | 609, 195 | 708, 176 |
| Cursor: length by table, field after field, inlined | 85, 2.65 | 108, 2.36 | further: 933 | further: 975 |
| Lengths first, inlined | 84, 2.78 | 88, 3.18 | further: 979 | further: 1,059 |
| Lengths first, pairs inlined | 51, 3.46 | 61, 3.84 | further: 891 | further: 925 |
| Lengths first, pairs shared, slack needed | 57, 3.68 | 67, 3.96 | 1,306, 391 | 1,298, 408 |
| **The same, exact buffer (proposed)** | 65, 3.79 | 73, 4.08 | 1,638, 435 | 1,695, 464 |

What it shows:

- **The parallelism is real, and is the smaller part.** Against the cursor, lengths first
  runs more instructions (232 against 226 with Clang, 278 against 255 with GCC) in fewer
  cycles: 2% fewer with Clang, 19% with GCC.
- **The pair writer is the larger part.** It cuts instructions by about a quarter with
  Clang and a sixth with GCC, and raises the IPC too.
- **The digit loop's cost is misprediction:** 5 a line for mixed lengths, none in the
  others. With every number at 5 digits it takes 107 and 177 cycles.
- **A pair needs only its own two lengths first.** A cursor that moves by pairs, inlined,
  equals lengths first with Clang (51 cycles) and is slower with GCC (80 against 61).
  Computing every length is still preferred, because it gives the exact room check.
- **Sharing the writers limits the compiler.** It cannot interleave work across a call,
  so there only the processor overlaps the chunks. Inlining saves 6 cycles a line and
  costs about 500 bytes a format. Whether either compiler interleaves the inlined chunks
  was not inspected.

The text equalled `std::format`'s in 3.8 million comparisons for each compiler, at every
buffer size from 0 to 12 past the text, with guard bytes, and under ASan and UBSan.

### Counted beside a list of parts

Decision 0253 had a third way to write a line, now withdrawn from it and a candidate for
item 1: `write(buffer, "GET status=", s, ", bytes=", b, ...)`. Each line becomes a list of
its parts on the stack, and one shared function adds up the lengths, checks the room and
writes any list. The rows below count all four forms in one way: every section of code and
constants in an object file with one, two and five four-`u32` formats, `-O2`, on
2026-12-25. The two forms of this phase were written anew from "Design" above, since the
first prototype is not in the tree. So these numbers compare with each other, and not with
the table above.

| Form | Clang: one, two, five | further | GCC: one, two, five | further | ns a line, Clang, GCC |
|---|---|---|---|---|---|
| By hand: `format_integer` and `memcpy` behind a cursor | 613, 1,029, 2,217 | 401 | 883, 1,320, 2,595 | 428 | 63, 56 |
| A list of parts, one shared writer | 642, 975, 1,954 | 328 | 799, 1,174, 2,279 | 370 | 85, 82 |
| `format_to`, digit loop, shared writer | 522, 772, 1,522 | 250 | 838, 1,125, 1,980 | 286 | 85, 67 |
| `format_to`, lengths first, pairs shared, exact buffer | 1,318, 1,736, 2,944 | 407 | 1,303, 1,741, 3,031 | 432 | 17, 19 |

"Further" is a quarter of the way from one to five. The times are for mixed lengths on the
5950X at a load of about 5, best of 60: they only indicate. Each form's text equalled
`snprintf`'s in 400,000 comparisons with the room from 2 bytes short to 11 over.

- The digit loop bound to its format is smaller than the list, with both compilers.
- The list is slower than writing by hand: it counts each number's digits in a loop of its
  own before it writes them.
- The pairs cost no more for a further format than writing by hand, and take about a
  third of its time or less.
- On AArch64 (Clang, size only) a further format is 447 bytes by hand and 234 as a list;
  the two `format_to` forms were not counted there.

**Open edges:** `u64`, signed numbers, padding, hex, strings and doubles (a double's
length is known only after it is rounded). NEON is not written. On AArch64 and RV32 only
the size is measured, with the scalar fallback: 1,579 then 473 bytes, and 2,619 then 599,
against 711 then 247, and 801 then 350, for the digit loop. No 32-bit or in-order core is
timed, and there the compiler's interleaving should matter most. The times are
throughput, one line after another, not the latency of one line.

**Errors.** These do not compile: an unmatched brace, an unknown spec, a spec its type
does not take, a count of fields that differs from the arguments, and an unsupported
type. A buffer too small is a value (decision 0096: the caller handles it):
`format_to` returns `std::optional<std::size_t>`, empty when it does not fit, with the
buffer untouched. It is not `format_integer`'s 0, because an empty text is a valid
result. `format<"...">(args...)` returns the text by value in a buffer of the largest
size and cannot fail; it takes only fields with a compile-time maximum.

**Version one takes** what its two users need, meaning what `std::format` means by it:

| Argument | Specs |
|---|---|
| integers of every width; not `char`, `bool` or an enum | `{}`, `{:0N}`, `{:x}`, `{:0Nx}` |
| `std::string_view` and string literals | `{}` |
| `double` (item 4) | `{:.Nf}`, `{:+.Nf}`, N from 0 to 9 |

`{{` and `}}` are literal braces. A double outside the fast path's range has no useful
maximum (up to 309 digits), so it goes to the cold path, which asks `format_fixed`'s exact
code for the length. Left out: alignment, dynamic widths, octal, shortest doubles, locale
and output to anything but a span. User types wait: an address is formatted to its own
text and passed as a string. A hook is added when a caller needs one.

**Where it lives:** `libraries/core/charconv`, in a header of its own,
vtr/charconv/format.hpp. It needs only the writers there, and a program that does not
include it is unchanged. Decision 0109 is amended for the digit table and the second fixed
path. The formatter needs **a new decision record, "compile-time formats"**: the grammar,
the room rule, the error value and the budgets.

## Who uses it

| Call site today | Verdict |
|---|---|
| `format_status` (`platforms/web-host/common/include/vtr/web_host/status_line.hpp`): about 30 writes of integers, two-digit times and texts | **First user** (item 3) |
| `web`'s `time_page.cpp`: about 100 writes, with fixed decimals through its own `writer::fixed` | **Second user** (item 4); closes 12d's item on it |
| `log::write_duration`, `hatproto`'s and `nmea`'s sentences | Later, if smaller; the sentences keep a checksum as they write |
| `examples/reverse-proxy/proxy_app.hpp`, which calls `snprintf` for its reply | Later; shows that an application has nothing better today |
| `http`'s response head; `/metrics` (JSON) | No: the head's fields are conditional with one short number, and `json` writes its own |
| `telemetry::format_line` | No: it cleans and cuts names as it writes |

**`log` stays as it is.** It already checks `{name}` templates at compile time, but it
stores the values and formats them later, in one shared function. A formatter for each
message would add code to every message. The two may share the literal-string type.

**`vtr/core/printf.hpp` stays too.** About 560 console `print` calls under `hal/`,
`platforms/` and `examples/` share one interpreter, and the compiler checks them already.
At 200 bytes or more each, converting them would only grow the images. `core` also cannot
depend on `charconv`.

## Budgets, each a test

- **Size of a format:** two example programs, with one and with eight four-integer
  formats, compared by a footprint test. At most 1,800 bytes for the first and 500 for
  each further one, on x86-64 and AArch64 with both compilers. This replaces the earlier
  1,000 and 250: the speed costs 240 to 290 bytes a format. A 32-bit target takes the
  digit loop, chosen when it is compiled, at no more than 400 for each further one,
  unless item 1 shows that the pair is worth 600 there. No writer may appear twice.
- **An unused formatter:** no bytes, by `footprint.py diff` on an image that has none.
- **Compile time:** at most 20 ms for each further format. The first prototype took about
  5 ms with Clang and 6 ms with GCC; the new design is not timed. Recorded by a benchmark,
  since a time limit in a test would be unreliable.

## Items

- [ ] 1. The full experiment, go or no-go, on a quiet machine under the `measure` lock,
      with `insn.py` and hardware counters; only scratch code and benchmark cases.
  - [ ] The table above again, with the open edges: `u64`, signed, padded, hex and string
        fields, and one line's latency as well as throughput. Read the generated code to
        see whether each compiler interleaves the chunks.
  - [ ] The list of parts as a third candidate ("Counted beside a list of parts"): it needs
        no format string, and loses to the digit loop in bytes on x86-64. AArch64 and the
        32-bit targets are not compared.
  - [ ] The other targets: NEON against the scalar pair, and RV32 and Cortex-M. QEMU
        counts instructions but does not model a pipeline, so what in-order cores gain
        stays unproven until there is hardware; the verdict says so.
  - [ ] Settle 12d's question of why `format_integer<int64_t>` reads 21.3 ns.
  - [ ] New `charconv_bench` cases that stay: integers of 1 to 19 digits and of mixed
        lengths, `format_fixed` at 0, 3 and 6 places, and the status line.
  - [ ] A real status line and time-page row, on the two hosted compilers and the no-OS
        targets, with stack use.
  - **Lengths first with pairs:** a go if the status line takes at least 30% fewer cycles
    than with the digit loop, on both compilers, and the budgets hold. If not, the
    formatter keeps the digit loop behind the same interface and the 250-byte budget.
    **Formatter:** a go if the status line costs at least 25% fewer instructions than
    today and its code is at most 10% larger; the pair writer may use up to its budget
    instead, if the owner accepts that (question 5). **Integer writer:** a go
    if 7 digits cost at least 20% fewer instructions, no length over 5% more, and an image
    grows at most 512 bytes. **Fixed path:** a go if at least three times faster for at
    most 1 KiB, and only in programs that write doubles.
  - Done when the numbers are in `charconv`'s README and the verdicts here. If the
    formatter is a no-go, the phase stops and the owner decides what remains.
- [ ] 2. The integer writer: two digits a division from a 200-byte table, inside
      `detail::format_decimal`, still one copy, same results, usable in constant
      evaluation. Item 1 says whether the formatter's single writer should replace it
      instead, so that a program does not carry both.
  - Done when tests cover every power of ten and its neighbours, each width's limits,
    padding, and exact and one-byte-short buffers; mutation entries kill a wrong index,
    odd-digit branch and length; `charconv_values_qemu` passes on the five no-OS presets;
    and `charconv_integer_only_footprint` still finds one writer.
- [ ] 3. The formatter for integers and strings, its decision record, and `format_status`
      written with it.
  - Done when results equal `std::format`'s over random values and every buffer size; a
    test shows that each compile error is one; the SSE2 and scalar pair writers agree;
    mutation entries kill a wrong length, a wrong position, a store past the buffer and a
    write before the check; a no-OS image runs it on each architecture;
    the budgets are tests; the status line's tests pass unchanged; and
    `footprint.py diff --symbols` on hello_web is recorded for `kvm-x86_64` and
    `qemu-aarch64`.
  - The format is the program's, never a peer's, so the parser needs no fuzz target. A
    fuzz target covers values and buffer sizes.
- [ ] 4. Fixed doubles: a fast path in `format_fixed` (multiply the significand by a power
      of five, shift, round half to even on the exact remainder), the double specs, and
      the time page written with them.
  - simd-charconv's version stops at 4 places in 64 bits. The page writes 6, so the
    product takes two words, to 9 places; the bound is proved in the source.
  - The page's ties change from half away from zero to half to even.
  - Done when `charconv_exact_oracle` covers both sides of the switch, ties, carries
    ("9.9995"), negative zero and each precision; a test and the fuzz target compare the
    fast and exact paths; mutation entries kill a wrong tie rule, shift and bound; and
    `linux-fma` and the no-OS presets pass.
- [ ] 5. Close: an adversarial review in a fresh session, the README and CHANGELOG, 0109's
      amendment, 12d's two items ticked, and item 1's measurements repeated beside the
      first ones, a missing gain included.
- [ ] 6. uProf beside VTune. The owner, 2026-12-23: "this PC has amd uprof on it. the same
      repo with this charconv work has a skill for using uprof. as part of the work, it
      should be integrated into the repo alongside the vtune skill." No skill file was in
      simd-charconv, only a tool and documents, so this is written anew.
  - [x] Timer profiles of Windows builds by function, without elevation:
        `tools/perf/uprof.py`, its tests and mutation entries, and the `profile-uprof`
        skill.
  - [x] The decision record has its number: decision 0223
        (`design/decisions/0223-uprof-profiling.md`), auto-accepted on 2026-12-23.
  - [x] Hardware counters of a whole Windows program: `uprof.py --counters`, through
        Windows' own tracing and an elevated runner that the owner had installed on
        2026-12-24 (`tools/perf/counters/`, decision 0223). uProf itself refuses them
        while WSL2 is enabled, elevated too.
  - [ ] Hardware counters by function of a Windows program. Windows delivers no counter
        samples here (0223, "Evidence"). Item 1 counts its Linux builds instead. Closing
        this needs the owner: turn WSL2 off for a session, or accept the gap.
- [ ] The benchmarks repeat one input (WR-T6, S; from the whole-repository review, placed
      by the lead 2026-12-23): `opaque("1234567")` each time
      (`libraries/core/charconv/benchmarks/charconv_bench.cpp`), so the branch predictor
      learns it. Before this phase chooses between designs by such a number, the cases
      take a table of varied inputs (lengths and values) in a fixed order.

Each item is one worker's batch. Item 2 can be dropped without stopping item 3.

- From phase 12g, hex digits written by loops in other components:
  - [ ] Other code writes hex digits with loops of its own, which
    `charconv::format_hex` could do: `json`'s writer, `http`'s request head and
    server response, `web`'s error page, `log`'s text form, `core`'s printf and
    the UEFI runtime. `core` is below `charconv` and keeps its own.

## Notes

### What the review of simd-charconv found

Version 0.8, not under git. It only writes numbers: JSON and Content-Length reading gain
nothing.

- **Size** (the lead's figures, Clang 20 `-O2`, three `u32` fields, its scalar back end):
  3,815 bytes for one format and about 3,030 for each further one, 504 of them a table.
  Plain `format_integer` calls take about 188.
- **Speed**, indicative, for that line: 8.6 ns, against 15.6 for the prototype and about
  50 for plain calls. Its lead comes from inlining. For a 7-digit integer: 3.7 ns, against
  10.2 for vtr and 7.6 for two digits a division in vtr's shape. For a `.3f` double: 10.0
  against 99.7. AVX2 helps only from about 13 digits.
- **Correctness:** 60,000 differential rounds under ASan and UBSan found no wrong digit,
  and NEON was right under `qemu-aarch64`. An unterminated `char[4]` argument writes 63
  bytes into an 8-byte span (its document requires a terminator). `{:a}` of a subnormal
  `float` is not the shortest text its document promises. Under Clang 20 three of its test
  programs abort: one for a libstdc++ bug, one for that `{:a}`, one unconfirmed.
- **Fit:** its headers do not compile freestanding. Its dispatch could choose AVX2 in an
  image whose interrupt hook saves only x87 and SSE state.
- **Provenance:** no licence file. `third_party/` holds real Dragonbox and floff sources,
  which the library does not use. No copied code or table was found in the library, but
  whether codex reproduced someone's code cannot be checked. **So everything here is
  written from this description, without opening the old source.**

**Left behind:** the format engine, SIMD kernels, dispatch, batches, shortest doubles
(they are `std::to_chars`; 12d keeps that work), string and sink forms, experiments,
result files and `third_party/`.

**Not checked:** AVX-512, MSVC and `windows-clang`, Cortex-M, its full suite under GCC,
and quiet-machine times.

### Risks

- **Size returns** as specs and types are added. Each new one needs a named caller and
  passes the budgets.
- **Strings, doubles and mixed widths** may cost more than the four `u32` measured, and
  gain less. Item 1 measures the real lines before anything is built.
- **Two writers in SSE2 and scalar code** must give the same text; item 3 compares them.
- **Two fixed paths can disagree.** Item 4's comparison and the exact oracle guard it.
- **12i moves the time page** to `platforms/web-host/` (its item 6). Item 4 comes after
  that, or both edit one file.

### Questions for the owner

1. **Is this the formatter you meant**, with version one's short list of types and specs?
   Recommended: yes, growing only when a caller needs more.
2. **Was all of simd-charconv generated by codex, and was it given any source?**
   Recommended: write anew whatever the answer.
3. **Which milestone?** Answered on 2026-12-23: M6, beside 12h, which measures the images
   of both first users (the status line on the hosts with a display, the time page at
   `/ntp`) and comes after 12i's move of the page.
4. **What becomes of `C:\dev\simd-charconv`?** Recommended: put it under git as it is and
   keep it outside vtr.
5. **Is the speed worth the bytes?** Answered on 2026-12-23: yes, about 450 bytes for a
   further four-field format in place of 190. 32-bit targets keep the digit loop, as
   recommended.
