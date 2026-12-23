# Phase 12j: Faster number formatting, from simd-charconv

Added on 2026-12-23. The owner's words that day: "Have a background agent review the
repo at C:\dev\simd-charconv. I had another agent (codex) develop it. i'm interested in
bringing its code into this repo. Create a phase doc for integrating it".

Everything below is Claude's proposal: what is taken, the order and the place in the
milestones are not decided until the owner says so ("Questions for the owner").

**What vtr's users get:** pages, logs and metrics with many numbers cost less to write,
through the `vtr::charconv` calls they already make. They get no second library and no new
API unless item 5 finds a user for one.

**The verdict of the review:** take two small scalar algorithms, rewritten in
`libraries/core/charconv`, if item 1's measurement says they pay. Leave the SIMD code, the
format engine and everything around them. simd-charconv only writes numbers. It has no
parser, so reading JSON numbers or a Content-Length gains nothing from it.

**Reached when** item 1's numbers are recorded with a go or no-go for each candidate; each
candidate that got a go is in `vtr::charconv` with the evidence its item names; the tree
has one number-formatting library, with no simd-charconv name, file or macro in it; and
the review (item 6) has nothing open.

## What the review found (2026-12-23)

The repository is version 0.8, about 5,000 lines of format-engine headers over an integer
and a float layer, with SSE2, AVX2, AVX-512 and NEON kernels. It is not under git.

**Correctness.** No wrong digit was found in the parts proposed for taking:
- A differential run of 60,000 rounds found no difference and no sanitizer report (Clang
  20, ASan and UBSan, each output ending at an unmapped page). It covered integer batches
  on scalar, SSE2 and AVX2, `.3f` doubles against glibc, the exact shortest-double model
  against `std::to_chars`, five compiled formats against `std::vformat`, and buffers one
  byte short.
- The NEON batch kernel, which its authors never ran, gave 200,000 correct batches of
  eight under `qemu-aarch64`. AVX-512 has never run anywhere, here included.
- An unterminated `char[4]` argument to `format_to` wrote 63 bytes into an 8-byte span
  (ASan, heap-buffer-overflow). The API document requires a terminator, so the caller is
  at fault, but a checked span should not overflow for it. Not taken.
- `{:a}` of a subnormal `float` gives `0.000002p-126` where `std::format` gives `1p-149`:
  the same value, but not the shortest text its document promises. Not taken.
- Its own tests: under GCC 14 two test files do not compile and that build was not
  finished; the nine programs built pass. Under Clang 20 three programs abort. One is
  libstdc++'s `std::format` returning an empty string for `{:#.0f}` of the largest
  double; one is the `{:a}` difference above; the third (the float key test) stops in a
  format that holds `{:a}`, and its cause was not confirmed.

**What its speed is made of.** The shortest, scientific and general conversions of a
double call the hosted `std::to_chars`, which an image does not have. Its own integer code
is scalar for most inputs: automatic mode picks AVX2 only for values of about 13 digits
and more, or for large batches.

**Indicative times** (Ryzen 9 5950X under WSL2, Clang 20 `-O2`, one run, fastest of 400 to
600 passes, 1-minute load 10 to 20: not measurements to decide on, which is why item 1
exists), in ns:

| Case | vtr today | two digits a division, vtr's shape | simd-charconv scalar | AVX2, per number of a pair |
|---|---|---|---|---|
| integer, 3 digits | 7.8 | 7.6 | 2.5 | 7.2 |
| integer, 7 digits | 10.2 | 7.6 | 3.7 | 7.3 |
| integer, 12 digits | 14.4 | 8.6 | 5.8 | 7.6 |
| integer, 19 digits | 21.4 | 12.6 | 10.4 | 8.0 |
| a log line of four integers | 42.5 | 35.1 | 13.1 (compiled format) | |
| double, `.3f` | 99.7 | | 10.0 | |
| double, shortest | 323.9 | | 41.1 (`std::to_chars`) | |

The third column is a scratch writer in the shape vtr requires: one shared out-of-line
copy. For short numbers most of simd-charconv's gain comes from inlining at every call,
which `charconv_integer_only_footprint` forbids. A typical Content-Length has 2 to 5
digits, and the in-memory minimal GET takes 334 ns (`http`'s README, another machine), so
**no visible gain is expected on a small response**. Pages with hundreds of numbers may
gain.

**Size** (x86-64, Clang 20 `-O2`, text and constants): vtr's integer writer 242 bytes;
simd-charconv's scalar one 545, of which 360 are tables; two compiled formats of three and
four fields 5,591; its runtime dispatch with the SSE2 and AVX2 kernels 38,804. The file
with the two formats compiled in 1.5 s, against 0.25 s for vtr's writer.

**Fit with vtr's rules:**
- None of its three main headers compiles with `-ffreestanding` (hosted `<charconv>`,
  `<string>` and others). RV32 and Cortex-M were not tried.
- Failures are `std::errc` values, standard exceptions or `std::abort`, not decision
  0096's.
- Features are chosen at run time with CPUID and inline `xgetbv`, which `ci.sh deps`
  refuses in a portable library. The check does allow intrinsics with a scalar fallback,
  as `http`'s head scan uses.
- In an x86-64 image that dispatch could choose AVX2 whenever firmware left it enabled.
  The interrupt hook saves only x87 and SSE state (`hal/x86_64/README.md`), so a hook
  using AVX would corrupt the interrupted code's registers. An AArch64 handler may use
  NEON; RV32 and Cortex-M33 have no vector unit in the profiles vtr builds.

**Provenance.** There is no licence file for the project's own code. `third_party/` holds
the real Dragonbox and floff sources (Boost or Apache 2.0 licences); the library does not
include them. No Ryu, Dragonbox or Eisel-Lemire table or code was found in the shipped
library, and its source list says "link only; no imported code". Digit-pair tables and
digit counts from the bit width are widely published techniques. The SSE2 kernel resembles
Wojciech Muła's published two-number method, which its research plan cites. **Whether
codex reproduced someone's code from memory cannot be checked**: there is no history.
Writing the two algorithms anew from the description here, without opening the old
source, keeps that doubt out of vtr.

## What is taken and what is not

| Part | Decision proposed | Reason |
|---|---|---|
| Scalar integer writer: two digits a division from a 200-byte table | Take the algorithm (item 2) | Faster from about 7 digits, small, works on every target |
| Fixed-precision doubles by 64-bit integer scaling | Take the algorithm (item 3) | About ten times faster than the exact path, needs no large table |
| Compile-time formats, checked against their arguments | Leave the code; decide on the idea (item 5) | 5,000 lines and kilobytes per few formats; `log` already checks message literals at compile time |
| SSE2, AVX2, AVX-512, NEON kernels, dispatch, batches | Leave | Slower than scalar below about 13 digits; vtr has no columns of long integers to write; the register hazard above |
| Shortest doubles | Leave | It is `std::to_chars`; the work stays 12d's item on Ryu-style digits |
| The exact constexpr float model | Leave | `charconv_exact_oracle` already checks against exact rationals |
| `std::string` and sink forms, prepared formats, strategy macros | Leave | Hosted containers, or controls for its own research |
| Experiments, profilers, result files, research plan, `third_party/` | Leave | Research record; vtr takes no third-party code |

## What happens to `libraries/core/charconv`

It stays the one library, `vtr::charconv`. `format_integer`, `format_fixed` and their size
constants keep their signatures and results, so no caller changes: the new code goes
behind them. `format_double`, `to_integer` and `to_double` are untouched. Decision 0109
(its item 6 covers the number conversions) is amended for the digit table and the second
fixed path; no new record is needed for items 1 to 4.

12d keeps its open `charconv` items. Two meet this phase and are ticked there when it
lands: the slow `format_integer<int64_t>` (item 2) and `writer::fixed` in `web`'s status
page (item 4).

## Items

- [ ] 1. Go or no-go, before any library change: a `measure` run on a quiet machine, under
      the lock, with instructions from `insn.py`.
  - [ ] First settle 12d's question of why `format_integer<int64_t>` reads 21.3 ns, so the
        baseline is right.
  - [ ] New `charconv_bench` cases: integers of 1, 3, 5, 7, 12 and 19 digits, a mix of
        lengths that defeats branch prediction, and `format_fixed` at 0, 3 and 6 places.
        They stay whatever the verdict.
  - [ ] The share of instructions spent in number formatting for a minimal response,
        web-app's `/stats`, hello-web's `/metrics`, a JSON array of 1,000 numbers, and a
        log line.
  - [ ] Both candidates as scratch code, on x86-64 and as instruction counts on AArch64,
        RV32 and Cortex-M (64-bit division is a libgcc call on the last two).
  - Integers are a go if a 7-digit number costs at least 20% fewer instructions, no length
    costs more than 5% more, one of the listed pages costs at least 1% less, and the
    `kvm-x86_64` image grows by at most 512 bytes. Fixed doubles are a go if they are at
    least three times faster and add at most 1 KiB to a program that calls `format_fixed`
    and nothing to one that does not.
  - Done when the table is in `charconv`'s README and each verdict is written here. If
    both are no-go, items 2 to 4 are proposed to the owner for closing.
- [ ] 2. The integer writer, if it got a go: two digits a division inside
      `detail::format_decimal`, still one shared copy, usable in constant evaluation.
  - Done when `charconv_test`, `charconv_format_test` and `charconv_fuzz` pass with cases
    at every power of ten and one either side, every width's limits, `min_digits`
    padding, and buffers exact and one byte short; mutation entries kill a wrong table
    index, a wrong odd-digit branch and a wrong length; `charconv_values_qemu` passes on
    the five no-OS presets; `charconv_integer_only_footprint` still finds one writer; and
    `footprint.py diff --symbols` on `kvm-x86_64` and `qemu-aarch64` is recorded.
- [ ] 3. The fixed fast path, if it got a go: in `format_fixed`, multiply the significand
      by a power of five, shift, and round half to even on the exact remainder, all in 64
      bits. Anything that does not fit takes today's exact path.
  - The proof of the bound (which precisions and exponents fit) is written in the source.
    simd-charconv stops at 4 places for a double.
  - Done when `charconv_exact_oracle` covers both sides of the switch between paths, exact
    ties, carries into a new digit ("9.9995"), negative zero and each precision; a test
    compares both paths on the same random values; `charconv_fuzz` does the same;
    mutation entries kill a wrong tie rule, an off-by-one shift and a wrong bound; and the
    `linux-fma` preset and the five no-OS presets pass.
- [ ] 4. The callers. `format_fixed` has no caller outside tests today, so item 3 helps
      nobody until 12d's `writer::fixed` item is done: do it here, with the page's tests.
  - The rounding of exact ties changes from half away from zero to half to even; the
    page's expected texts are checked for it.
  - `vtr/core/printf.hpp` (the HAL consoles) stays as it is: `core` cannot depend on
    `charconv`, and a console is not a hot path. `wide`'s conversions stay too: they
    write a wider type.
  - Done when item 1's page and log measurements are repeated and recorded beside the
    first ones, a missing gain included.
- [ ] 5. Decide whether vtr wants a compile-time format, for example a response head or a
      metrics line whose text and buffer size are checked by the compiler. No code before
      a named user and the owner's yes.
  - A go needs its own decision record (a compile-time format over `vtr::charconv`: scope,
    size per format, compile time, errors by decision 0096), and its implementation
    becomes a phase item then. The bar proposed: no larger than the calls it replaces, and
    under 0.1 s of compile time per format.
- [ ] 6. Close: an adversarial review of the changed code in a fresh session, the README,
      CHANGELOG and decision 0109's amendment, and 12d's two items ticked.

Items 2 and 3 with item 4 are one worker's batch each; item 1 is a batch of its own.

## Risks

- **The gain may be invisible.** Item 1 is there to stop the work cheaply.
- **Provenance.** Covered by writing anew; it stays a doubt if source is copied instead.
- **Size.** The digit table must not reach a program that formats no number. Inlining the
  writer at each call would win more time and lose the one-copy rule.
- **Two fixed paths can disagree.** Item 3's comparison test and the exact oracle are the
  guard.
- **32-bit targets.** 64-bit multiplication and shifts are slow there; if item 1 shows a
  loss on a target, that target keeps today's path, chosen at compile time.

## Questions for the owner

1. **Is it enough to take two algorithms and leave the rest?** Recommended: yes. The
   evidence for the SIMD parts is against them for the numbers vtr writes.
2. **May the code be used at all?** Was all of it generated for you by codex, and do you
   know of any source it was given? Recommended: rewrite from this description in any
   case, so the answer does not hold up the work.
3. **Do you want compile-time formats in vtr**, and for what? Recommended: not now;
   reopen when a user is named.
4. **Where does this go?** Recommended: M18, beside 12d, since no earlier milestone needs
   it. Alternatives: M6 with 12h, if item 1 shows a gain on hello-web's pages (item 1
   alone could run in M6 to find out); or fold items 1 to 4 into 12d and drop this phase.
   PLAN.md's milestone table does not name the phase until you choose.
5. **What becomes of `C:\dev\simd-charconv`?** Recommended: put it under git as it is, so
   its research record cannot be lost, and leave it outside vtr.

## Not checked by the review

AVX-512; the MSVC and `windows-clang` builds; RV32 and Cortex-M; its complete test suite
under GCC; the image size of any part; quiet-machine times; and the share of a real
request spent writing numbers.
