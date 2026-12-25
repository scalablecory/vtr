# 0253: Numbers and text, in one call each

- Status: proposed
- Date: 2026-12-25
- Phase: 12m (batch 2)
- Governs: `libraries/core/charconv/`, `libraries/core/parse/`, `libraries/core/wide/`,
  `libraries/core/fmath/`, `libraries/core/linalg/`

## Context

Five small libraries of `libraries/core/` do their work exactly, and leave the last step
to the program. Their guides (12l) show it: an array, a length and a cast between a number
and its text; a loop in every parser that serves the library; a formula from a book in the
middle of a poll; a column of ones to say "a straight line". Phase 12m lists each such
line, and this record says which calls replace them.

What the owner said that bears on it:

- "the goal is that the usage has beautiful exciting UX with a confident flexibility and
  feature set" (2026-12-23).
- On `charconv`: "rather than simd, perhaps it can be kept to just a scalar version."
- On the size of compile-time formats: "two formats added 5.6KB, you mean that every
  format results in 2.75KB of code generated?" and "i'm still very interested in
  decoupling each 'chunk' of the format. ... we would need a clear experiment showing this
  works".
- "any math or audio primitives you build would be separate shippable bits of the
  library."

The calls themselves are Claude's, from writing the guides. The owner has not asked for
them one by one.

**What this is not.** Phase 12j is the compile-time format string,
`format_to<"up {}:{:02}">(...)`, with lengths first and two digits at a time. It waits for
its experiment (M6). Nothing here decides it. Item 1's text object is what its by-value
form can return, and item 4 keeps its two promises: the whole length is known before the
first byte is written, and a text that does not fit leaves the buffer as it was.

## The programs, as their author would write them

These are the specification. Each becomes an example of its library with checked output,
and the program that its guide begins with.

**`charconv`**: a form, a clock, and a line for a buffer of one's own.

```cpp
double sum = 0;
for (const std::string_view typed : {"12.50", "7", ".25", "3,20", "1e999"})
  if (const auto amount = cc::to_double(typed))
    sum += *amount;
  else
    std::puts(cc::describe(amount.error()));
std::puts(cc::fixed(sum, 2).c_str()); // 19.75

auto time_of_day(unsigned seconds) {
  return cc::text(cc::digits(seconds / 3600 % 24, 2), ":", cc::digits(seconds / 60 % 60, 2),
                  ":", cc::digits(seconds % 60, 2));
}
std::puts(time_of_day(25509).c_str()); // 07:05:09

char line[64];
if (const auto text = cc::write(line, path, " -> ", status, " in ", cc::fixed(ms, 1), " ms"))
  serial.write(*text); // a view of what is in `line` now
else
  serial.write("(a path that is too long)"); // and `line` is as it was
```

**`parse`**: the text of a mail, however the network cut it. This is all of the parser.

```cpp
class mail_text {
public:
  static constexpr std::size_t lookahead = 3; // the most bytes that one decision looks at

  decision step(vtr::parse::cursor& text, auto& print) {
    if (at_line_start_ && text[0] == '.') {
      if (!text.has(3)) // the end of the mail, or only of a dot?
        return decision::need_more;
      const bool last = text[1] == '\r' && text[2] == '\n';
      text.skip(last ? 3 : 1);
      at_line_start_ = last;
      return last ? decision::done : decision::next;
    }
    at_line_start_ = false;
    if (const auto words = text.until(vtr::parse::any_of<'\r', '\n'>); !words.empty()) {
      print(words);
      return decision::next;
    }
    if (!text.has(2))
      return decision::need_more;
    if (text[0] != '\r' || text[1] != '\n')
      return decision::failed; // a CR or an LF alone
    text.skip(2);
    print(std::string_view("\n"));
    at_line_start_ = true;
    return decision::next;
  }

private:
  bool at_line_start_ = true;
};

mail_text mail;
if (vtr::parse::run(mail, pieces, print) != vtr::parse::status::done)
  std::puts("(the rest of the mail is missing)");

vtr::parse::feeder<mail_text> from_a_connection; // no number to keep in step
CHECK(!vtr::parse::testing::check_parser<mail_text>(mail_with_dots)); // at every cut
```

**`wide`**: a factorial, and sixty digits from the command line.

```cpp
std::printf("52! = %s\n", wide::text(orders).c_str());

const auto typed = wide::from_text<uint256>(argv[1]);
if (!typed)
  std::printf("%s: %s\n", argv[1], cc::describe(typed.error())); // 12,5: invalid number

const auto ns = wide::to<std::uint64_t>(uint128(ticks) * 1'000'000'000u / ticks_per_second);
if (!ns)
  std::puts("longer than 64 bits of nanoseconds");
```

**`fmath`**: a die, and a poll.

```cpp
const auto die = vtr::fmath::chi2_test(came_up);    // std::array<int, 6>
if (die && die->p < 0.01)
  std::puts("not a fair die");

const auto tea = vtr::fmath::share_interval(52, 100); // 95 of 100 such polls
std::printf("between %.0f%% and %.0f%%\n", 100 * tea->from, 100 * tea->to);
```

**`linalg`**: a kitchen scale.

```cpp
const vector<5> readings{{84213, 95541, 107094, 129870, 175790}};
const vector<5> grams{{0, 100, 200, 400, 800}};
const auto scale = vtr::linalg::fit_line(readings, grams, {.typical_miss_below = 2}); // grams
if (!scale)
  return std::puts("a loose wire, or a wrong weight"), 1;
std::printf("an apple: %.1f g, give or take %.1f\n", (*scale)(104310), scale->typical_miss());
```

**The five together**: the same scale, but its readings come over a wire in pieces, a line
each: `84213 0`. The parser knows lines, `charconv` knows numbers, `linalg` the line
through them, and the answer goes into the buffer that the program names. No part knows
another; the program puts them together.

```cpp
class weighings { // lines of two numbers: what the sensor says, and the grams on it
public:
  static constexpr std::size_t lookahead = 1;

  decision step(vtr::parse::cursor& text, auto& weighing) {
    if (const auto part = text.until(vtr::parse::any_of<' ', '\n'>); !part.empty())
      return word_.add(part) ? decision::next : decision::failed; // longer than 24
    const auto number = cc::to_double(word_);
    const bool line_ends = text[0] == '\n';
    if (!number || line_ends != have_reading_)
      return decision::failed;
    if (line_ends)
      weighing(reading_, *number);
    reading_ = *number;
    have_reading_ = !line_ends;
    word_.clear();
    text.skip(1);
    return decision::next;
  }

private:
  vtr::parse::word<24> word_; // a number that a cut went through is put together here
  double reading_ = 0;
  bool have_reading_ = false;
};

vtr::linalg::line_fitter points; // keeps a few numbers, not the points
vtr::parse::feeder<weighings> wire;
while (auto piece = serial.read())
  if (wire.feed(*piece, [&](double reading, double grams) { points.add(reading, grams); }) ==
      vtr::parse::status::failed)
    return complain();
char answer[48];
if (const auto scale = points.fit({.typical_miss_below = 2}))
  serial.write(*cc::write(answer, "an apple: ", cc::fixed((*scale)(104310), 1), " g\r\n"));
```

The last line shows a limit of it: whoever dereferences the result of `write` without
looking has the old mistake back. It is safe here because 48 is more than the longest that
the parts can be. `cc::text(...)` in its place needs no such thought.

## Alternatives

- **A stream, `out << a << b`.** Familiar, and each `<<` is a call and a check of its own;
  the text is half there when it stops fitting. Rejected.
- **The format string of 12j now.** Shorter still to read. It is accepted for M6 behind an
  experiment on the two-digit writer, and its fast form costs more for each format
  (Evidence). Building it here would skip the experiment. The parts here are the small
  form, not a rival: when 12j lands, its record says which of the two a guide shows.
- **`std::format("{}", value)` for `wide`,** as its guide wished. A formatter needs
  `<format>`, which portable code here does not include (decisions 0005 and 0038) and
  which costs each file that includes it about two seconds. `wide::text(value).view()`
  goes into `std::format`. **This is less than the wish**, and the guide says so.
- **`pos.available(2)`, the wish of `parse`'s guide,** with the rest as it is. It mends
  the name lookup and leaves the four rules that nobody gets right the first time.
- **`fmath`'s functions overloaded for `float`,** as `<cmath>` has them. Today
  `fmath::sqrt(a_float)` calculates in `double`: an overload would change such a result
  without a word, and make `fmath::sqrt(2)` ambiguous. No caller with a `float` was found
  in the tree (150 source files of the media and time libraries compiled with such
  overloads deleted, 2026-12-25), so this is about programs outside it. The names of C,
  `sinf` and `powf`, change nobody's results, and say at the call what is calculated.
- **Tables of 10 KB,** as Ryu and `fast_float` have them. Decision 0109 refused them for
  their size. Item 8's table has 840 bytes.

## Decision

### For all five

- **1. One kind of text.** `charconv::text<N>` holds its characters, their number and a
  zero at the end. It has `c_str()`, `view()` and `size()`, and becomes a
  `std::string_view` where one is wanted. Nothing allocates, anywhere in this record.
  `c_str()` and the view last as long as the object: in a call, to its end. With Clang a
  view kept from an object that is gone is a warning (`lifetimebound`); GCC 14 has no such
  attribute.
- **2. Additions.** No call that exists changes its meaning or its result, and no file
  outside these five has to change. `format_integer`, `format_double` and `format_fixed`
  become `[[nodiscard]]`: only `charconv`'s own example drops one. `format_hex` does not,
  because `color` drops its length, rightly.

### `charconv`

- **3. Makers.** Each returns a text that has room for every value of its type, so none
  can fail:
  - `text(parts...)`: joined parts. A part is a whole number, a string literal, a `char`
    or another text. A `string_view` has no greatest length and does not compile here; a
    bare `double` does not either, and the message names `fixed` and `shortest`. `bool`,
    enumerations and character arrays that are no constants are refused too.
  - `digits(value, 2)`: at least so many digits, 1 to 20, zeros in front.
  - `hex(value)` and `hex(value, 4)`: lower case.
  - `fixed(value, 2)`: that many digits after the point, 0 to 17, rounded as
    `format_fixed` rounds. **From 1e17 on it writes the shortest form**, `1e+300` and not
    three hundred digits. Otherwise each text would take 330 bytes of a small stack for
    numbers that nobody reads. `format_fixed` still writes them all.
  - `shortest(value)`, for `double` and `float`: `0.1f` is `0.1`. A NaN or an infinity is
    `nan` or `inf`, as with `fixed`; `format_double` still panics on one, because its text
    is for reading back.

  The counts of digits are constants, checked by the compiler. For one that is known only
  at run time there are `format_integer` and `format_fixed`.
- **4. `write(buffer, parts...)`** puts the same parts, and any `string_view`, into a
  buffer that the caller names. It gives a view of what it wrote, as a `[[nodiscard]]`
  `std::optional`. All lengths are added up first. A text that does not fit is no value,
  and not a byte of the buffer has changed. No zero is added. A part must not lie in the
  buffer.
- **5. One writer for all formats.** A line becomes a list of parts on the stack, and one
  function, never inlined, writes any list. So a further format costs its literals, the
  list and one call. Whole numbers are in that function; a `double` is a text before it
  gets there, so a program without one links no floating point, as today.
- **6. `to_float` and `format_float`.** Read by way of `double`, a long text can be
  rounded twice and come out one step off; written so, 0.1 has seventeen digits.
- **7. `to_double` and `to_integer`** stay the way in, and what they refuse stays.
- **8. A time that hardly depends on the number.** The shortest digits come from
  Schubfach (R. Giulietti, "The Schubfach way to render doubles") and a text of up to
  nineteen digits is read by Lemire's method ("Number parsing at a gigabyte per second"),
  both with scalar arithmetic only. Both need powers of ten to 128 bits, and share one
  table of 840 bytes, from which one multiplication by a power of five makes any of them.
  The compiler calculates the table from its definition; a test compares all 685 powers
  with exact ones. This amends decision 0109, item 6: "no tables" becomes "no large
  tables". The texts and the bits are the same as today.
  - Writing no longer uses the big decimal, and its 3 KB of stack become some hundred
    bytes.
  - Reading keeps the big decimal for one case: more than nineteen digits that lie so
    close to the middle between two doubles that the first nineteen do not decide. So a
    long text can still take some 35 ns for each of its bytes, and the guide keeps the
    advice to limit the length. Short texts can no longer be slow.
  - The size: a program that only writes gets smaller, one that only reads grows by about
    1.4 KB (Evidence). `hello_web` on `kvm-x86_64` writes and does not read.

### `parse`

- **9. `step`: one decision.** A parser is a class with a `lookahead` and a `step`. The
  library calls `step` again and again while there is a byte. `step` looks, takes bytes
  once, and returns: `next`, `need_more`, `done` or `failed`. Leaving at a cut and coming
  back is the library's work.
- **10. `cursor` is a class, not a template.** Where a decision needs bytes of two pieces,
  the library joins at most `lookahead` of them in an array of its own, and calls the same
  compiled `step`. `until` and `take(n)` give only bytes that lie together in the caller's
  piece, as a view into that piece, never into the array. So a span over a cut cannot be
  asked for, and a parser is compiled once and not twice.
- **11. The library keeps the rules**, on any text that takes the path, cut or not:
  - `text[i]` and `skip(n)` for bytes that `has` was not asked about (the first is always
    there);
  - `has(n)` with more than `lookahead`;
  - a second `skip`, `until` or `take`, or a look, after bytes were taken;
  - `need_more` when `has` did not say that bytes were missing;
  - 64 decisions in a row that take nothing, which would go on for ever.

  Each is a panic that names the rule. They are mistakes in the parser and not in its
  input: no text from a stranger causes one in a parser that keeps them. **One rule stays
  with the author:** a `step` that returns `need_more` runs again, so it must not have
  counted or printed anything. `check_parser` finds that.
- **12. Around it:** `run(parser, pieces, sink)`, also for one `string_view` and with the
  place where it stopped; `feeder<parser>`, which takes the number from the parser;
  `any_of<'\r', '\n'>` and `not_digit` as ready kinds of bytes, compared sixteen at a time
  where `find` does it now; `word<N>`, which puts a short word together across cuts and
  says no when it is longer than `N`; `testing::check_parser<P>(text)`, which cuts the
  text at every place and compares what came out.
- **13. `run(It&, End, Sink&)` stays** as it is, for `http`'s request head, which pays for
  every instruction and is not touched. The guide shows `step` and names the other in one
  sentence. `parse` does not depend on `charconv`: a length in a text is a `word`, and
  the program gives it to `to_integer`.

### `wide`

- **14. `text(value)`** gives a `charconv::text` with room for every value of that width.
  It calculates nineteen digits (nine on 32-bit processors) for each division, and
  `to_chars` gets the same speed.
- **15. `from_text<uint256>(text)`** takes the grammar of `to_integer` and gives its
  errors. `from_decimal` stays, for constants with separators.
- **16. `to<std::uint64_t>(value)`** has a value only if the number fits, for built-in and
  wide types of either sign.
- **17. `wide` depends on `charconv`,** for one kind of text and one kind of error, and so
  `fmath` and `linalg` do too. Each still ships alone, with what it needs: two more small
  libraries in the build, and nothing of them in a program that does not call them.
  Items 14 and 15 are in a header of their own, `<vtr/wide/text.hpp>`. The alternative is
  a second text type and a second enumeration in `wide`.

### `fmath`

- **18. Answers, in `<vtr/fmath/statistics.hpp>`.** Both are `std::optional`, and empty
  for a question without an answer.
  - `chi2_test(counts)` for "all equally likely", and `chi2_test(counts, expected)`, where
    `expected` is in any scale (`{9, 3, 3, 1}`) and is brought to the same total.
    `{.fitted = 1}` says how many values came from the same counts. The result has `p`,
    `statistic`, `degrees` and `least_expected`, which should be 5 or more: the guide says
    what that means.
  - `share_interval(yes, asked, 0.95)`: `from` and `to`, by Wilson's formula, never
    outside 0 to 1.
- **19. `float`, in `<vtr/fmath/single.hpp>`:** `sqrtf`, `expf`, `expm1f`, `logf`,
  `log1pf`, `powf`, `sinf`, `cosf`, `tanf`, `asinf`, `acosf`, `atanf`, `atan2f`, `cbrtf`
  and `hypotf`. They calculate in `float` and whole numbers only, which is the point of
  them on a chip whose hardware has no `double`. The goal is within 1 unit in the last
  place (2 for `powf`), and what is measured goes into the README. The reference is
  `long double` or mpmath; each function of one argument is compared once for all of its
  four billion values, and a sample of them in the test.
- **20. `tan`, `asin` and `acos`** for `double`, within 2 units in the last place.
- **21. The compiler option comes along:** `vtr::fmath` has `-ffp-contract=off` as an
  interface option. **What that does to a user:** all of their files that link it are
  compiled so, and a loop of their own there is no longer fused into multiply-adds. That
  can cost them speed. The alternative is what we have: a sentence in the guide, and other
  digits for whoever misses it. The guide says how to take the option off for a file that
  has none of these functions in it.

### `linalg`

- **22. `fit_line(x, y)` and `fit_polynomial<2>(x, y)`** give a `std::optional`: a fit
  that is called like a function, with `slope()` and `offset()` or `coefficient(k)`, and
  `typical_miss()` in the unit of `y`. They take two `vector<N>`, or two spans whose
  length is known only at run time; spans of different lengths panic. There is no fit, and
  so no value, for fewer points than unknowns, for readings that are all the same, and for
  a NaN, an infinity or an overflow.
- **23. `typical_miss()`** is the root of the squared misses' sum over (points less
  unknowns). With as many points as unknowns nothing is known about it, and it is
  infinite. So a limit then refuses, where 0 would look perfect.
  `{.typical_miss_below = 2}` puts the limit into the call.
- **24. `line_fitter` and `polynomial_fitter<2>`** take one point at a time and hold a
  triangle of at most (unknowns + 1)² numbers, however many points come. They add each by
  rotations (Givens), so the condition number is not squared. `fit_line` is written with
  them. They measure from the first `x`: times in milliseconds since 1970 no longer lose
  their digits, a trap that the guide has to warn of today.
- **25. `nnls` says `full_rank`:** the columns are independent, so its answer is the only
  one. False means that there may be others. It is found with one more factorization,
  whose cost to `estimation`, the only caller, is measured.

### What each new call does when it cannot

No call here allocates. "Bytes" are code and constants; those marked `~` are goals, to be
replaced by measured ones when the item lands.

| Call | does not fit | is no number | empty | bytes |
|---|---|---|---|---|
| `text(...)` | cannot happen | does not compile | an empty text | 270 to 450 once, then 210 to 430 a format |
| `digits`, `hex` | cannot happen | does not compile | | ~100 once |
| `fixed`, `shortest` | cannot happen | `nan`, `inf` | | ~60 beside `format_fixed` or `format_double` |
| `write(buffer, ...)` | no value, buffer untouched | does not compile | an empty view, which is a value | as `text` |
| `to_float` | `out_of_range`; too close to 0 is 0 | `invalid` | `invalid` | ~150 beside `to_double` |
| `parse::run`, `feeder` | a `word<N>` says no; the feeder holds fewer than `lookahead` | the parser says `failed` | `need_more` | 1,120 to 1,500 for `mail_text`, rules included |
| `wide::text` | cannot happen | does not compile | | ~400 a width |
| `wide::from_text` | `out_of_range` | `invalid` | `invalid` | ~300 a width |
| `wide::to<T>` | no value | does not compile | | ~40 a pair of types |
| `chi2_test` | | no value for a NaN, a negative count, an `expected` that is not above 0, or no degree of freedom left | no value, also for counts that are all 0 | ~300 beside `chi2_sf` |
| `share_interval` | | no value for a NaN, `yes` outside 0 to `asked`, a confidence outside 0 to 1 | no value for nobody asked | ~300 beside `normal_quantile` |
| `fit_line`, `line_fitter` | no value for an overflow | no value | no value | ~900 for each count of unknowns |
| `sinf` and the others | infinite, as C has it | NaN | | ~200 to 900 each |

## How a duration becomes a text

`time`'s guide wishes for `time::text(took)`, "2.500 ms". Its worker writes it with
item 3: `time::text` returns a `charconv::text`, made with
`charconv::text(whole, ".", charconv::digits(thousandths, 3), " ms")` in one branch for
each unit. A text converts to a larger one, so that the branches have one type. It is
built when `time` asks for it, not here.

## Order

1. `charconv`: item 8 first, alone, since it changes no text; then items 1 to 7.
2. `parse`, and `wide`.
3. `linalg`, and `fmath`.
4. The program with all five, an example of `linalg`.
5. Guides, a second reader's grades, then the gates, once.

New paths in `parse` go into `parse_seam_fuzz` as the same grammar written as a `step`,
and those of `to_float` and `from_text` into fuzz targets too, in the commit that adds
them.

## Not now

- Columns (`%8s`) and signs for positive numbers: `printf` takes a text for the first.
- Upper-case hexadecimal, and other bases.
- The t distribution, and with it the average of a few measurements. It needs the
  incomplete beta function. The guide names the gap.
- `lgamma` of negative numbers; the statistics in `float`.
- `format_integer`'s own speed: phase 12j, item 1, asks why it reads 21.3 ns.
- Moving `io::text`, `color::hex_text` and `timebase::moment_text` onto item 1's type.
  They look the same to a user already.

## Consequences

- There are two ways to write a parser and, after 12j, two to write a line. Each guide
  shows one.
- To be revisited if the experiment of 12j finds that its formats cost no more than
  item 5's; then the parts are only another spelling and one of them should go.
- To be revisited if a user of `fmath` measures that item 21 costs them.

## Evidence

Scratch programs of 2026-12-25 on a Ryzen 9 5950X, not library code, `-O2` with
`-ffp-contract=off`, Clang 20 and GCC 14. The machine had other work (load 3 to 4), so the
times only indicate; quiet ones come with the benchmarks.

**A further format.** Lines of four `u32` fields and their literals, as in phase 12j's
table. "By hand" is `format_integer` and `memcpy` behind a cursor. Bytes of code and
constants in the object file with one, two and five formats:

| | one | two | five | each further |
|---|---|---|---|---|
| by hand, Clang x86-64 | 613 | 1,029 | 2,217 | 401 |
| `write`, Clang x86-64 | 642 | 975 | 1,954 | 328 |
| `text`, Clang x86-64 | 674 | 1,039 | 2,114 | 360 |
| by hand, GCC x86-64 | 883 | 1,320 | 2,595 | 428 |
| `write`, GCC x86-64 | 799 | 1,174 | 2,279 | 370 |
| `text`, GCC x86-64 | 853 | 1,282 | 2,549 | 424 |
| by hand, Clang AArch64 | 692 | 1,153 | 2,478 | 447 |
| `write`, Clang AArch64 | 571 | 811 | 1,507 | 234 |
| `text`, Clang AArch64 | 595 | 859 | 1,627 | 258 |

"Each further" is a quarter of the way from one to five. The owner's 2.75 KB is 0.23 to
0.42 KB here. Phase 12j's table counts otherwise (its digit loop is 195 bytes for a
further format with Clang, its proposal 435), so its numbers do not compare with these. A
32-bit processor is not measured yet; it is before item 5 lands.

**Item 8.** 20 million random doubles and as many floats written, and as many texts of 1
to 19 digits read as each, compared with libstdc++'s `to_chars` and `from_chars` and, for
`float`, glibc's `strtof`: none differs, with either compiler, and all 685 powers are
exact. In the tree the judge is exact arithmetic (`charconv_exact_oracle`), and glibc only
a second opinion.

| | today | item 8 |
|---|---|---|
| digits of 1e-300 | 16 µs (the guide, same machine) | 28 to 38 ns |
| digits of 0.1 | not measured on this machine | 28 to 38 ns |
| value of `1e-300`, without scanning the text | 1.9 µs (the guide) | 9 to 12 ns |
| bytes to write, Clang | 5,590 (`format_double`, big decimal) | 1,549, and the layout as it is |
| bytes to read, Clang | 4,087 (`to_double`, big decimal) | about 1,370 more |

**Items 9 to 11.** The mail of 4,121 bytes in one piece; every cut into two and three
pieces of a short mail gave the same text, status and place:

| | `run` today | `step` | `step` without item 11 |
|---|---|---|---|
| Clang | 1,765 ns | 1,057 ns | 994 ns |
| GCC | 1,689 ns | 605 ns | 600 ns |
| Clang, bytes in the object file | 2,592 | 2,216 | 1,166 |
| GCC, bytes in the object file | 1,521 | 2,460 | 1,371 |

Part of the gain is `any_of`, which compares sixteen bytes at once, where the example's
own kind of byte looks at one; how much was not separated. Item 11 costs up to 6% of the
time and about 1,000 bytes, most of them the texts of its panics. They go into one shared
function with short texts.
