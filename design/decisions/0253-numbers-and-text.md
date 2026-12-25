# 0253: Numbers and text, in one call each

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-25)
- Date: 2026-12-25
- Phase: 12m (batch 2)
- Governs: `libraries/core/charconv/`, `libraries/core/parse/`, `libraries/core/wide/`,
  `libraries/core/wide-text/`, `libraries/core/fmath/`, `libraries/core/linalg/`

## Context

Five small libraries of `libraries/core/` do their work exactly, and leave the last step
to the program. Their guides (12l) show it: an array, a length and a cast between a number
and its text; a loop in every parser that serves the library; a formula from a book in the
middle of a poll; a column of ones to say "a straight line". Phase 12m lists each such
line, and this record says which calls replace them.

What the owner said that bears on it:

- "the goal is that the usage has beautiful exciting UX with a confident flexibility and
  feature set" (2026-12-23).
- On `charconv`: "rather than simd, perhaps it can be kept to just a scalar version. and
  it also shouldn't include every possible plan for the format, but rather a very specific
  plan that is bound to the format (constexpr parsing) and then to the inputs
  (compile-time binding). it's hard to imagine so much space taken for each format."
- On the size of compile-time formats: "two formats added 5.6KB, you mean that every
  format results in 2.75KB of code generated?" and "i'm still very interested in
  decoupling each 'chunk' of the format. ... we would need a clear experiment showing this
  works".
- "any math or audio primitives you build would be separate shippable bits of the
  library."

The calls themselves are Claude's, from writing the guides. The owner has not asked for
them one by one.

**A line of several parts is phase 12j's.** Its `format_to<"up {}:{:02}">(...)` is the
plan bound to the format that the owner described, and the owner accepted about 0.45 KB of
code for each further format (2026-12-23, 12j). This record first proposed a call that
joins parts, `text(a, ":", b)`, whose list a shared function walks at run time. That is
another thing than what was described, and it is larger than 12j's small form as well
(Evidence). It is not built. It is a third candidate in 12j's experiment. What is built is
the text of **one** number, which is what 12j's by-value form can return too.

## The programs, as their author would write them

These are the specification. Each becomes an example of its library with checked output,
and the program that its guide begins with.

**`charconv`**: a form, a clock, and a line of a log.

```cpp
double sum = 0;
for (const std::string_view typed : {"12.50", "7", ".25", "3,20", "1e999"})
  if (const auto amount = cc::to_double(typed))
    sum += *amount;
  else
    std::puts(cc::describe(amount.error()));
std::puts(cc::fixed(sum, 2).c_str()); // 19.75

std::printf("%s:%s:%s\n", cc::digits(seconds / 3600 % 24, 2).c_str(),
            cc::digits(seconds / 60 % 60, 2).c_str(), cc::digits(seconds % 60, 2).c_str());

std::printf("%s -> %u in %s ms\n", path, status, cc::fixed(milliseconds, 1).c_str());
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
  // The input ended here, inside a mail. May it?
  bool finish(auto&) { return false; } // no: only the dot ends a mail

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
const auto die = vtr::fmath::chi2_test(came_up); // std::array<int, 6>
if (die && die->p_value < 0.01)
  std::puts("not a fair die");

if (const auto tea = vtr::fmath::share_interval(52, 100)) // in 95 of 100 such polls
  std::printf("between %.0f%% and %.0f%%\n", 100 * tea->from, 100 * tea->to);
```

**`linalg`**: a kitchen scale, and one whose sensor also feels the temperature.

```cpp
const vector<5> readings{{84213, 95541, 107094, 129870, 175790}};
const vector<5> grams{{0, 100, 200, 400, 800}};
const auto scale = vtr::linalg::fit_line(readings, grams, {.typical_miss_below = 2}); // grams
if (!scale)
  return std::puts("a loose wire, or a wrong weight"), 1;
std::printf("an apple: %.1f g (the scale misses its own five weights by %.1f g)\n",
            (*scale)(104310), scale->typical_miss());

const auto outdoors = vtr::linalg::fit_linear({readings, celsius}, grams,
                                              {.typical_miss_below = 2});
if (outdoors)
  std::printf("the same apple at 4 degrees: %.1f g\n", (*outdoors)(103870, 4.0));
```

**The five together**: the same scale, but its readings come over a wire in pieces, a line
each: `84213 0`. The parser knows lines, `charconv` knows numbers and `linalg` the line
through them. No part knows another; the program puts them together.

```cpp
class weighings { // lines of two numbers: what the sensor says, and the grams on it
public:
  static constexpr std::size_t lookahead = 1;

  decision step(vtr::parse::cursor& text, auto& weighing) {
    if (const auto part = text.until(vtr::parse::any_of<' ', '\n'>); !part.empty())
      return word_.add(part) ? decision::next : decision::failed; // longer than 24
    const bool line_ends = text[0] == '\n';
    text.skip(1);
    return word_ends(line_ends, weighing) ? decision::next : decision::failed;
  }
  // The wire closed. The last line may come without its line end; half a line may not.
  bool finish(auto& weighing) {
    return (word_.empty() && !have_reading_) || word_ends(true, weighing);
  }

private:
  bool word_ends(bool line_ends, auto& weighing) {
    const auto number = cc::to_double(word_);
    word_.clear();
    if (!number || line_ends != have_reading_)
      return false;
    if (line_ends)
      weighing(reading_, *number);
    reading_ = *number;
    have_reading_ = !line_ends;
    return true;
  }

  vtr::parse::word<24> word_; // a number that a cut went through is put together here
  double reading_ = 0;
  bool have_reading_ = false;
};

vtr::linalg::line_fitter points({.typical_miss_below = 2}); // a few numbers, not the points
const auto add = [&](double reading, double grams) { points.add(reading, grams); };
vtr::parse::feeder<weighings> wire;
while (auto piece = serial.read())
  if (wire.feed(*piece, add) == vtr::parse::status::failed)
    return complain("no weighing");
if (wire.finish(add) != vtr::parse::status::done)
  return complain("the wire closed in the middle of a line");
if (const auto scale = points.fit())
  std::printf("an apple: %s g\n", cc::fixed((*scale)(104310), 1).c_str());
```

## Alternatives

- **Parts joined at run time**, or a stream, `out << a << b`. See Context: a line is
  12j's.
- **`std::format("{}", value)` for `wide`,** as its guide wished. A formatter needs
  `<format>`, which portable code here does not include (decisions 0005 and 0038) and
  which costs each file that includes it about two seconds. `wide::text(value).view()`
  goes into `std::format`. **This is less than the wish**, and the guide says so.
- **`pos.available(2)`, the wish of `parse`'s guide,** with the rest as it is. It mends
  the name lookup and leaves the four rules that nobody gets right the first time.
- **A parser without `finish`, and the end reported as `need_more`.** This record had it.
  Its own program then lost the last weighing of a wire that closed without a line end,
  and nothing said so.
- **`fmath`'s functions overloaded for `float`,** as `<cmath>` has them. Today
  `fmath::sqrt(a_float)` calculates in `double`: an overload would change such a result
  without a word, and make `fmath::sqrt(2)` ambiguous. No caller with a `float` was found
  in the tree (150 source files of the media and time libraries compiled with such
  overloads deleted, 2026-12-25), so this is about programs outside it. The names of C,
  `sinf` and `powf`, change nobody's results, and say at the call what is calculated.
- **`-ffp-contract=off` forced on every user of `fmath`** as an option of its target. It
  would reach their own loops too. Measured first (Evidence): no stated bound breaks
  without it. Rejected.
- **Tables of 10 KB,** as Ryu and `fast_float` have them. Decision 0109 refused them for
  their size. Item 8's table has 840 bytes.

## Decision

### For all five

- **1. One kind of text.** `charconv::text<N>` holds the characters of a number, how many
  they are, and a zero at the end. It has `c_str()`, `view()` and `size()`, and becomes a
  `std::string_view` where one is wanted. Nothing allocates, anywhere in this record.
  `c_str()` and the view last as long as the object: in a call, to its end. With Clang a
  view kept from an object that is gone is a warning (`lifetimebound`); GCC 14 has no such
  attribute.
- **2. Additions.** No call that exists changes its meaning or its result, and no file
  outside these five has to change. `format_integer`, `format_double` and `format_fixed`
  become `[[nodiscard]]`: only `charconv`'s own example drops one. `format_hex` does not,
  because `color` drops its length, rightly. Callers that become shorter are converted
  where the files are the PC's. Those of the Linux lead (`log`, `json`'s writer, `color`,
  `http`, `http2`, `mdns`, `web`) are an open item of phase 12m, with the list.

### `charconv`

- **3. Makers.** Each returns a text that has room for every value of its type, so that no
  value can fail to fit:
  - `digits(value, 2)`: at least so many digits, 1 to 20, zeros in front; without a count,
    the plain number.
  - `hex(value)` and `hex(value, 4)`: lower case, up to 16 digits.
  - `fixed(value, 2)`: that many digits after the point, 0 to 17, rounded as
    `format_fixed` rounds. **From 1e17 on it rounds to 15 digits and adds an exponent**,
    `1e+300` and not three hundred digits. Otherwise each text would take 330 bytes of a
    small stack for numbers that nobody reads. `format_fixed` still writes them all. Such
    a text may read back as another number, and the header and the guide say so. The
    shortest form would read back, but it needs the other way to a number's digits, and
    made every program with a `fixed` 2.8 KB larger for a case that it never meets.
  - `shortest(value)`, for `double` and `float`: `0.1f` is `0.1`. A NaN or an infinity is
    `nan` or `inf`, as with `fixed`; `format_double` still panics on one, because its text
    is for reading back.

  A count may be known only at run time. The text has room for the largest one, and there
  is one check. A count outside its range is a mistake in the program and a panic that
  names the range. The guide says to check a count that a user typed.
- **4. A line of several parts** waits for phase 12j.
- **5. Pay for what is used.** `digits` and `hex` need no floating point, and a program
  without `fixed` and `shortest` links none, as today.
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
    long text can still be built to be slow, at most about 90 ns for each of its bytes (a
    text of 25 characters: 2.2 µs), and the guide keeps the advice to limit the length. A
    text of up to nineteen digits can no longer be slow.
  - Numbers that people write, such as 12.25, keep their short path of one division: it
    is faster than the general way, and needs 200 bytes.
  - The size, with Clang on x86-64: a program that only writes loses 2.5 KB, one that only
    reads gains 1.2 KB. `hello_web` on `kvm-x86_64` writes and does not read.

### `parse`

- **9. `step`: one decision.** A parser is a class with a `lookahead`, a `step` and a
  `finish`. The library calls `step` again and again while there is a byte. `step` looks,
  takes bytes once, and returns: `next`, `need_more`, `done` or `failed`. Leaving at a cut
  and coming back is the library's work.
- **10. `cursor` is a class, not a template.** Where a decision needs bytes of two pieces,
  the library joins at most `lookahead` of them in an array of its own, and calls the same
  compiled `step`. `until(kind)` and `up_to(n)` give only bytes that lie together in the
  caller's piece, as a view into that piece, never into the array. So a span over a cut
  cannot be asked for, and a parser is compiled once and not twice. **`up_to(n)` may give
  fewer than `n`**, at least one: as many as this piece has. The parser counts down what
  is missing, as for a body whose length came first.
- **11. The library keeps the rules**, on any text that takes the path, cut or not:
  - `text[i]` and `skip(n)` for bytes that `has` was not asked about (the first is always
    there);
  - `has(n)` with more than `lookahead`;
  - a second `skip`, `until` or `up_to`, or a look, after bytes were taken;
  - `need_more` when `has` did not say that bytes were missing, or after bytes were taken;
  - 64 decisions in a row that take nothing, and in a feeder a message of no bytes: both
    would go on for ever.

  Each is a panic that names the rule. They are mistakes in the parser and not in its
  input: no text from a stranger causes one in a parser that keeps them. **One rule stays
  with the author:** a `step` that returns `need_more` runs again, so it must not have
  counted or printed anything. `check_parser` finds that.
- **12. The end of the input is a fact that a parser hears.** `run(parser, pieces, sink)`
  takes a whole text, and `feeder::finish(sink)` says that no more will come. Then:
  - If bytes are left that a decision had asked more for, `step` runs again, and
    `text.ended()` says that they are the last. So a `/` that might have begun `//` can
    still be decided. `need_more` there means that the text was cut off.
  - Then the parser's `finish(sink)` says whether the text may end here, and may hand out
    what it still has. **A parser without `finish` does not compile**, with a message that
    asks the question.
  - The answer is `done`, or `need_more` for a text that ended in the middle of something,
    or `failed`. A feeder that has read nothing since the last `done` is between two
    messages: that is `done`, and the parser is not asked.
  - A parser that looks behind a message can find two in the bytes that waited. Each call
    of `finish(sink)` ends one, as each call of `feed` does.

  A program that never calls `finish()` on its feeder is told nothing, and the library
  cannot see that. The guide's program has the call, and the paragraph on a connection
  that closes begins with it.
- **13. Around it:** `run` also takes one `string_view`, and a place to stop at and go on
  from, for a program that has more pieces later; that form does not end the text, unless
  its last argument, `input::ends`, says so. `feeder<parser>` takes the number from the
  parser. `any_of<'\r', '\n'>` and `not_digit` are ready kinds of bytes, compared sixteen
  at a time where `find` does it now. `word<N>` puts a short word together across cuts and
  says no when it is longer than `N`. `testing::check_parser<P>(text)` cuts the text at
  every place, ends it after every byte too, and compares what came out.
  - `run(It&, End, Sink&)` stays as it is, for `http`'s request head, which pays for every
    instruction and is not touched. Written with `step` on a copy, that head takes 54 to
    66% more instructions (Evidence), so both ways are needed.
  - `parse` does not depend on `charconv`: a length in a text is a `word`, and the program
    gives it to `to_integer`.

### `wide`

- **14. `text(value)`** gives a `charconv::text` with room for every value of that width.
  It calculates nineteen digits (nine on 32-bit processors) for each division, and
  `to_chars` gets the same speed.
- **15. `from_text<uint256>(text)`** takes the grammar of `to_integer` and gives its
  errors. `from_decimal` stays, for constants with separators.
- **16. `to<std::uint64_t>(value)`** has a value only if the number fits, for built-in and
  wide types of either sign. It is in `<vtr/wide/wide.hpp>`. A constant next to a `UInt`
  needs no `u`, which stopped the guide's second reader: `x * 10` converts while the
  program is compiled, and a negative constant or a signed variable does not compile.
- **17. `wide`, `fmath` and `linalg` do not bring `charconv` along.** Items 14 and 15 are
  in `<vtr/wide/text.hpp>`, and only a program that links `vtr::wide-text` needs
  `charconv`. That target is a small component beside `wide`, in a directory of its own.
  Two targets in one directory would share it in the build's list of components, and the
  dependency check could not tell which of them includes `charconv`. Two components that
  put headers into one `vtr/` directory exist already (`random` and `random-linux`).

### `fmath`

- **18. Answers, in `<vtr/fmath/statistics.hpp>`.** Both are `std::optional`, and empty
  for a question without an answer.
  - `chi2_test(counts)` for "all equally likely", and `chi2_test(counts, expected)`, where
    `expected` is in any scale (`{9, 3, 3, 1}`) and is brought to the same total.
    `{.fitted = 1}` says how many values came from the same counts. The result has
    `p_value`, `statistic`, `degrees` and `least_expected`, which should be 5 or more: the
    guide says what that means.
  - `share_interval(yes, asked, 0.95)`: `from` and `to`, by Wilson's formula, never
    outside 0 to 1.
  - `compare_shares(52, 100, 61, 100)`: `chi2_test`'s result for two groups. The guide's
    second reader missed it: it is what comes after the first poll.
- **19. `float`, in `<vtr/fmath/single.hpp>`:** `sqrtf`, `expf`, `expm1f`, `logf`,
  `log1pf`, `powf`, `sinf`, `cosf`, `tanf`, `asinf`, `acosf`, `atanf`, `atan2f`, `cbrtf`
  and `hypotf`. They calculate in `float` and whole numbers only, which is the point of
  them on a chip whose hardware has no `double`. As built, all but the arguments and the
  result is whole numbers, so of the compiler's options only `-ffast-math` changes a bit.
  The goal was 1 unit in the last place (2 for `powf`); each function of one argument,
  compared with `long double` at all four billion values, is within 0.65, and so is `powf`
  at 500,000 pairs.
- **20. `tan`, `asin` and `acos`** for `double`, within 2 units in the last place: as
  measured, 1 for `tan` and 1.3 for the others.
- **21. No compiler option is asked for.** The bounds that the guide states hold with and
  without `-ffp-contract=off` (Evidence). What differs is the last digit: between two
  machines, and between a table made by the compiler and the same function at run time.
  The guide says so, and that the option makes them equal. The tests run `fmath` both
  ways, so that a later change cannot break it unseen. Items 18 to 20 meet the same rule.

### `linalg`

- **22. `fit_line(x, y)` and `fit_polynomial<2>(x, y)`** give a `std::optional`: a fit
  that is called like a function, with `slope()` and `offset()` or `coefficient(k)`, and
  `typical_miss()` in the unit of `y`. They take two `vector<N>`, or two spans whose
  length is known only at run time; spans of different lengths panic. There is no fit, and
  so no value, for fewer points than unknowns, for readings that are all the same, and for
  a NaN, an infinity or an overflow.
  **`fit_linear({readings, celsius}, y)`** is the same for several inputs, with an offset,
  and its fit takes as many arguments. All three have the same options:
  - `typical_miss_below`: the limit, in the unit of `y`;
  - `through_zero`: no offset;
  - and a third list, a weight for each point: one of weight 4 counts as four points. A
    weight of 0 leaves the point out, a negative one is no fit.

  Calling the fit is the exact way. `offset()` and `coefficient(k)` are for the user's own
  `x`, counted from 0: they lose digits when all readings are far from 0, and the comment
  says so.
- **23. `typical_miss()`** is the root of the squared misses' sum over (points less
  unknowns). It says how far the line misses the points that it was made from, not how
  wrong one new answer can be; the guide and the programs use those words. With as many
  points as unknowns nothing is known about it, and it is infinite. So a limit then
  refuses, where 0 would look perfect. That holds for two points of weight 4 as well, and
  for points whose weights add up to no more than the unknowns.
- **24. `line_fitter`, `polynomial_fitter<2>` and `linear_fitter<2>`** take one point at a
  time and hold a triangle of at most (unknowns + 1)² numbers, however many points come.
  They add each by rotations (Givens), so the condition number is not squared. The
  functions of item 22 are written with them. They measure from the first point: times in
  milliseconds since 1970 no longer lose their digits, a trap that the guide has to warn
  of today. `lstsq` stays below them, for equations of another shape.
- **25. `nnls` says `full_rank`:** the columns are independent, so its answer is the only
  one. False means that there may be others. It is found with one more factorization.
  `estimation`'s `fit_noise`, the only caller, does not read it and pays 318 bytes with
  Clang and 38 with GCC (`-Os`), and 57,134 instructions for a fit of 12 points in place
  of 51,433. That is once for each characterization of a clock.

### What each new call does when it cannot

No call here allocates. "Bytes" are code and constants, measured with one call of each in
a program for x86-64 (Clang 20, `-Os`; GCC 14 makes them up to 130 bytes larger, but
`fit_polynomial<2>` 973 and `log1pf` 268). The first estimates were wrong: about 60 for
`fixed` and about 150 for `to_float`. `parse`'s are measured the same way, against a
program that has a panic already (GCC: 2,570, 3,014, 330 and 470). The goal for
`mail_text`, 1,120 to 1,500, is missed: it left out what the parsers of a program share,
1,100 bytes with Clang and 2,100 with GCC. Of Clang's 2,246, the seven texts of the rules
are 318, joining the bytes at a cut about 420, the loop over the pieces about 430, and the
compiled `step` with its `until` about 560. `wide`'s and `linalg`'s are above their goals
(GCC: 733, 449, 297; 2,023, 3,020, 3,126): the goals had been written without a trial. The
first `wide::text` took 2,326, since it brought the division by a number of any length
along.

| Call | does not fit | is no number | empty | bytes |
|---|---|---|---|---|
| `digits`, `hex` | cannot happen | does not compile | | 498 and 181, `format_integer` and `format_hex` in them |
| `fixed` | cannot happen | `nan`, `inf` | | 744 beside `format_fixed` |
| `shortest` | cannot happen | `nan`, `inf` | | 120 beside `format_double` |
| `to_float` | `out_of_range`; too close to 0 is 0 | `invalid` | `invalid` | 581 beside `to_double` |
| `parse::run`, `feeder` | a `word<N>` says no; the feeder holds fewer than `lookahead` | the parser says `failed` | the parser's `finish` says | 2,246 for `run` with `mail_text`, 2,824 for a `feeder`, 292 more with its `finish`; 1,119 for a second parser |
| `wide::text` | cannot happen | does not compile | | 732 for 256 bits |
| `wide::from_text` | `out_of_range` | `invalid` | `invalid` | 362 for 256 bits |
| `wide::to<T>` | no value | does not compile | | 123 from 256 bits to 64 |
| `chi2_test` | | no value for a NaN, a negative count, an `expected` that is not above 0, or no degree of freedom left | no value, also for counts that are all 0 | 479 beside `chi2_sf` |
| `share_interval` | | no value for a NaN, `yes` outside 0 to `asked`, a confidence outside 0 to 1 | no value for nobody asked | 506 beside `normal_quantile` |
| `compare_shares` | | no value for a NaN or a `yes` outside 0 to its `asked` | no value for an empty group, or when all or none said yes | 703 beside `chi2_sf` |
| `fit_line` and the other fits | no value for an overflow | no value | no value | 1,802 for a line, 2,047 for a parabola, 3,226 for two inputs |
| `sinf` and the others | infinite, as C has it | NaN | | 487 (`cbrtf`) to 1,588 (`powf`), 73 for `sqrtf`; all fifteen 7,147 |

## How a duration becomes a text

`time`'s guide wishes for `time::text(took)`, "2.500 ms". Its worker makes it with
`format_integer` twice, into an object of `time`'s own that looks like item 1's to a user.
When 12j's by-value form exists, it is one line. It is built when `time` asks for it.

## Order

1. `charconv`: item 8 first, alone, since it changes no text; then items 1 to 7.
2. `parse`. These two are the first part.
3. `wide`, `linalg` and `fmath`, the second part.
4. The program with all five, an example of `linalg`.
5. Guides, a second reader's grades, then the gates, once for each part.

New paths in `parse` go into `parse_seam_fuzz` as the same grammar written as a `step`,
and those of `to_float` and `from_text` into fuzz targets too, in the commit that adds
them.

## Not now

- Lines of several parts, and columns in a buffer: 12j. Signs for positive numbers.
- Upper-case hexadecimal, hexadecimal of `wide`'s numbers, and other bases.
- The t distribution, and with it the average of a few measurements, and the range in
  which one new answer of a fit lies. It needs the incomplete beta function. The guides
  name the gap.
- `lgamma` of negative numbers; the statistics in `float`.
- `format_integer`'s own speed: phase 12j, item 1, asks why it reads 21.3 ns.
- Moving `io::text`, `color::hex_text` and `timebase::moment_text` onto item 1's type.
  They look the same to a user already.

## Consequences

- There are two ways to write a parser, and both stay. The guide shows `step`; `run` is
  for a head of many short tokens where instructions count.
- Whoever compiles without `-ffp-contract=off` gets other last digits from `fmath` than
  the guide shows, within its bounds.

## Evidence

Scratch programs of 2026-12-25 on a Ryzen 9 5950X, not library code, `-O2` with
`-ffp-contract=off` unless said, Clang 20 and GCC 14. The machine had other work (load 3
to 6), so the times only indicate; quiet ones come with the benchmarks.

**A line of several parts**, the reason for item 4: phase 12j's file has the table
("Counted beside a list of parts"). A further format of the joined parts costs 328 and 370
bytes (Clang and GCC), of 12j's digit loop 250 and 286, and of its fast form 407 and 432.

**Item 8.** 20 million random patterns written as doubles and as floats, and 20 million
texts of 1 to 19 digits read, compared with libstdc++'s `to_chars` and `from_chars` and,
for `float`, glibc's `strtof`: none differs, with either compiler, and all 685 powers are
exact. In the tree the judge is exact arithmetic (`charconv_exact_oracle`), and glibc only
a second opinion.

| | today | item 8 |
|---|---|---|
| digits of 1e-300 | 16 µs (the guide, same processor) | 28 to 38 ns |
| digits of 0.1 | 281 ns | 28 to 38 ns |
| value of `1e-300`, without scanning the text | 1.9 µs (the guide) | 9 to 12 ns |
| bytes to write, Clang | 5,590 (`format_double`, big decimal) | 1,549, and the layout as it is |
| bytes to read, Clang | 4,087 (`to_double`, big decimal) | about 1,370 more |

The code in the tree: 38 to 51 ns to write 0.1 and the largest double, 8 to 32 ns to read
a whole text of up to twenty digits, `hello_web` on `kvm-x86_64` 1.1 KB smaller.

**Items 9 to 11.** The mail of 4,121 bytes in one piece; every cut into two and three
pieces of a short mail gave the same text, status and place. `finish` was not in it:

| | `run` today | `step` | `step` without item 11 |
|---|---|---|---|
| Clang | 1,765 ns | 1,057 ns | 994 ns |
| GCC | 1,689 ns | 605 ns | 600 ns |
| Clang, bytes in the object file | 2,592 | 2,216 | 1,166 |
| GCC, bytes in the object file | 1,521 | 2,460 | 1,371 |

Part of the gain is `any_of`, which compares sixteen bytes at once, where the example's
own kind of byte looks at one; how much was not separated. Item 11 costs up to 6% of the
time and about 1,000 bytes, most of them the texts of its panics. In the tree they go
through one shared function.

**`http`'s request head with `step`,** a copy over the same `request_builder`, with every
refusal only a "no" and so with less to do than the original. Instructions for a browser's
head of 458 bytes (callgrind, `-O2`), the original's first:

| | in one piece | cut in two, the mean of all places |
|---|---|---|
| Clang | 5,714 and 9,013 | 6,054 and 9,353 |
| GCC | 5,983 and 9,924 | 6,328 and 10,266 |

**Item 21.** `fmath_test` compiled as a user would (`-march=x86-64-v3`, contraction left
on) and as vtr does, both compilers. Every accuracy bound that it tests holds both ways:
`pow` 2 units at worst in the range for colors, `cbrt`, `hypot`, `sin`, `cos`, `atan` and
`atan2` 1, `log` 0.511 of the exact value; the incomplete gamma functions behind the
statistics are no worse. One check fails without the option, with both compilers: that a
constant made by the compiler equals the same `gamma_q` at run time. That is the
difference in the last digit that the guide names. The arguments are the test's random
samples, not all doubles.
