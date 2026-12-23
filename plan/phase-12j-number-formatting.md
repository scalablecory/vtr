# Phase 12j: Compile-time formats on faster number writers

Added on 2026-12-23. The owner's words that day: "Have a background agent review the
repo at C:\dev\simd-charconv. I had another agent (codex) develop it. i'm interested in
bringing its code into this repo. Create a phase doc for integrating it". Then, told what
each of its formats costs: "rather than simd, perhaps it can be kept to just a scalar
version. and it also shouldn't include every possible plan for the format, but rather a
very specific plan that is bound to the format (constexpr parsing) and then to the inputs
(compile-time binding). it's hard to imagine so much space taken for each format."

Claude's reading: compile-time formats are wanted, small, scalar and written anew. The
design, scope, budgets, order and milestone below are Claude's proposal.

**What vtr's users get:** one line in place of a run of `put` calls, checked by the
compiler against its arguments, about the same size and faster:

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

**Shared writers.** There is one out-of-line writer for each kind of value (decimal, hex,
fixed double), shared by every format and by `format_integer`. A format's own code is its
literals and its calls. Inlining the writers costs about 630 bytes a format against 190,
and `time_page.cpp` records what it did there: 15 KB for thirty calls.

**One room check.** The largest size is the literals plus each number's widest text, known
at compile time, plus the lengths of any strings, added at run time. If the buffer has
that much, everything is written with no further check. If not, the exact size is counted
first, and the text is written only if it fits. This differs from the lead's prototype,
which wrote a short buffer's text to a temporary. Counting needs no temporary, so the
stack does not grow with the format and a string needs no maximum. Item 1 confirms the
choice:

| Three `u32` fields: bytes for the first format, then each further one | Temporary | Count first (proposed) | Check every piece |
|---|---|---|---|
| x86-64, Clang 20 | 665, 188 | 718, 234 | 704, 206 |
| x86-64, GCC 14 | 884, 299 | 975, 360 | 861, 206 |
| AArch64, Clang 20 | 784, 245 | 812, 278 | 764, 206 |
| RV32, GCC 15 | 1,054, 470 | 938, 355 | 646, 182 |
| Time, room to spare | 15.4 ns | 15.9 ns | 29.4 ns |
| Time, short buffer that fits | 19.2 ns | 20.0 ns | 29.4 ns |

(`-O2`, text and constants; times from one run on a loaded machine, indicative. All three
gave correct text at every buffer size from 0 to 59. The third leaves a partial text when
it fails.)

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
At 200 bytes each, converting them would only grow the images. `core` also cannot depend
on `charconv`.

## Budgets, each a test

- **Size of a format:** two example programs, with one and with eight three-integer
  formats, compared by a footprint test. At most 1,000 bytes for the first and 250 for
  each further one with Clang 20 on x86-64; 400 for each further one with GCC and on
  RV32. No writer may appear twice.
- **An unused formatter:** no bytes, by `footprint.py diff` on an image that has none.
- **Compile time:** at most 20 ms for each further format. The prototype took about 5 ms
  with Clang and 6 ms with GCC. Recorded by a benchmark, since a time limit in a test
  would be unreliable.

## Items

- [ ] 1. Go or no-go, on a quiet machine under the `measure` lock, with `insn.py`; only
      scratch code and benchmark cases.
  - [ ] Settle 12d's question of why `format_integer<int64_t>` reads 21.3 ns.
  - [ ] New `charconv_bench` cases that stay: integers of 1 to 19 digits and of mixed
        lengths, `format_fixed` at 0, 3 and 6 places, and the status line.
  - [ ] The three room rules above, with a status line and a time-page row in place of
        three integers, on the two hosted compilers and the no-OS targets, with stack use.
  - **Formatter:** a go if the status line costs at least 25% fewer instructions than
    today, its code is at most 10% larger, and the budgets hold. **Integer writer:** a go
    if 7 digits cost at least 20% fewer instructions, no length over 5% more, and an image
    grows at most 512 bytes. **Fixed path:** a go if at least three times faster for at
    most 1 KiB, and only in programs that write doubles.
  - Done when the numbers are in `charconv`'s README and the verdicts here. If the
    formatter is a no-go, the phase stops and the owner decides what remains.
- [ ] 2. The integer writer: two digits a division from a 200-byte table, inside
      `detail::format_decimal`, still one copy, same results, usable in constant
      evaluation.
  - Done when tests cover every power of ten and its neighbours, each width's limits,
    padding, and exact and one-byte-short buffers; mutation entries kill a wrong index,
    odd-digit branch and length; `charconv_values_qemu` passes on the five no-OS presets;
    and `charconv_integer_only_footprint` still finds one writer.
- [ ] 3. The formatter for integers and strings, its decision record, and `format_status`
      written with it.
  - Done when results equal `std::format`'s over random values and every buffer size; a
    test shows that each compile error is one; mutation entries kill a wrong maximum, a
    wrong count and a write before the check; a no-OS image runs it on each architecture;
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

Each item is one worker's batch. Item 2 can be dropped without stopping item 3.

## What the review of simd-charconv found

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

## Risks

- **Size returns** as specs and types are added. Each new one needs a named caller and
  passes the budgets.
- **Strings, doubles and mixed widths** may cost more than the three integers measured.
  Item 1 measures the real lines before anything is built.
- **Two fixed paths can disagree.** Item 4's comparison and the exact oracle guard it.
- **12i moves the time page** to `platforms/web-host/` (its item 6). Item 4 comes after
  that, or both edit one file.

## Questions for the owner

1. **Is this the formatter you meant**, with version one's short list of types and specs?
   Recommended: yes, growing only when a caller needs more.
2. **Was all of simd-charconv generated by codex, and was it given any source?**
   Recommended: write anew whatever the answer.
3. **Which milestone?** Both first users are in hello-web's images: the status line on the
   hosts with a display, the time page at `/ntp`. Neither is on the path of an ordinary
   request. Recommended: M18, beside 12d, since no milestone needs it. Alternatives: M6
   (12h), which measures those images and comes after 12i's move of the page; or before
   12i in M5b, only if you want the collector to use it. PLAN.md's milestone table does
   not name the phase until you choose.
4. **What becomes of `C:\dev\simd-charconv`?** Recommended: put it under git as it is and
   keep it outside vtr.
