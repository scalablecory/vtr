# Self-review: silent wrong answers in the number libraries (12l, `math-defects`)

Date: 2026-12-24. Branch `math-defects`, from main 6f894430f, last work commit cf7f9c615,
merged as 4cfa97f17. The lead resolved four conflicts with `usage-windows` in
`tests/consumer/`; nothing of mine had to be fixed. The defects came from the reader of
the guides of `wide`, `linalg` and `fmath`, not from a test, a review or me: I had written
those guides and measured the programs in them.

## Why the tests of `nnls` passed

`nnls` did not end on one exact problem in ten. Its one test ran 3,000 random problems, 8
equations for 3 unknowns, and asked for the right thing (`converged`, x >= 0, the residual
of the best subset by brute force). Every input was of one kind, and the check had a hole:

- **Generic data only.** A and b were independent noise in -1 to 1. The residual was then
  never near zero, so the gradient was either plainly positive or plainly not, and the
  threshold that was wrong never decided anything. The case that decides it is the easy
  one: data that fit. Nobody thinks of the perfect input as the hard input.
- **One scale.** All columns had the same size, so the rank test's comparison with the
  largest column could not be wrong. No column was dependent, none a tie.
- **The oracle was the library.** The brute force solved each subset with `lstsq` of the
  same header, so a defect of `lstsq` was in both sides.
- **The tolerance was on the residual, not on x.** That is right for noise. For exact data
  the known x is a stronger check, and it needs no oracle at all.

What found it: whole numbers, x chosen first, b = A x, every order of the columns, units
from 1e-12 to 1e12, and exact fractions where the columns depend on each other.

### Other components with tests of that shape

From reading their tests and the thresholds in their headers. I ran nothing: each line is
a test that could not see such a defect, not a defect.

1. `estimation`, `ud_psd` (`kalman.hpp`): takes a pivot below 1e-30 of the *largest*
   diagonal for zero. That is `lstsq`'s old rank test: phase, frequency and drift have
   different units, so whether the drift's noise is dropped depends on the unit of time.
   The tests compare it with a Joseph filter at sizes near one, and at one set of clock
   scales. The first one to look at.
2. `estimation`, `fit_noise`: one simulated clock and one set of exact points, with only
   the drift absent there. It leans on `nnls` for coefficients that are zero, and no test
   has exact points with several terms absent, or checks that an absent term comes out as
   zero.
3. `estimation`, `weighted_line`: one data set of 50 points, and its oracle is `lstsq`. No
   exact line, no x that are all equal, no weights of very different size.
4. `linalg`, `ldlt`, `cholesky` and `ud`: thousands of random matrices, each with 1e-3 of
   the identity added, or three well separated scales. Between "well inside" and one
   singular 2 by 2 there is nothing: no matrix that is just positive definite, and `ldlt`
   and `cholesky` are each other's oracle for `solve`.
5. `filter-design`, `factor_cubic`: 27 products of three different numbers. Equal and
   nearly equal roots are missing, which is where it has a refusal for lost precision.
6. `servo`, `efc_model`: learned from codes spread evenly, plus one case with two codes
   that a review had to ask for. Codes that move little, the normal state of a locked
   oscillator, are not there.
7. `stability`, the cornered hats: random series with ratios of 1 to 25, and two exact
   sums. A clock far better than the others, whose answer is a difference of near equals,
   is not there; `fit_noise` skips what comes out negative, so that end is known.

Not of that shape: `robust`, `wide`, `timebase` and `stability`'s estimators have exact
integer oracles, `color` has published tables and a case that cannot converge,
`gain-curve` and `signal-filter` have `long double` references. `wide` failed for another
reason: no test wrote a result into its own operand.

## Which check would have found the `__int128` cut

None that we had, and not the new one alone either.

- Our own build cannot see it: `cmake/vtr.cmake` turns extensions off, and then
  `std::integral<__int128>` is false. A user's CMake has them on by default. Every preset,
  gate and fuzz target runs in the one world where the defect does not exist.
- `consumer_every_library` now compiles every header with extensions on. The headers with
  the cut compiled there without a word: a `static_cast` to 64 bits is silent, and a
  template that nobody calls is not even looked at. It finds other things (a type named
  twice, an ambiguous overload), not this one.
- `*_gnu_test` in the four libraries finds it, but I wrote those knowing what to look for.
- What would have found it before a reader: a source check. A function template
  constrained by `std::integral`, or its signed and unsigned forms, whose body casts the
  value to a 64-bit type, and which has no `sizeof(T)` bound. I did that search by hand
  over `libraries`, `hal` and `platforms`, and only the three were left after reading the
  hits. As a check with a named exception it would also stop the next one.

## What would have made me run windows-clang

The first fix was wrong, and the section above has the same mistake: the plain build is
not a world without the defect. The refusals hung on `std::integral`, which does not hold
for `__int128` with `-std=c++23`, nor ever with Microsoft's library. There `json` rounded
the value to a `double`, `nmea` made it a character, and `wide` did not convert it. The
lead's run on Windows found it and held the push; `math-defects-2` (4ebf2917a) is the
cure, which deletes the overload that such a value would fall into and asks no trait.

I had windows-clang under "not run" and thought no more of it. What would have helped:

- **A rule tied to the change, not to the platform.** The fix turned on a trait of the
  standard library, and Windows is the one preset here with another standard library. "A
  public header whose overloads or concepts depend on a standard library trait is tested
  on windows-clang at its first build" is a line that I would have followed.
- **A gate that says what it left out.** `check.py gate` tests on linux-gcc, linux-clang
  and linux-asan, and ends with "all steps passed". For a component that the registry
  lists for Windows it could end with "windows-clang: not run" (`plan/tools.md`, C66).
- **The same case in the plain test.** I tested only the `_gnu` build, where I knew the
  defect to be. In the plain test the case is red on linux-gcc, in seconds: `json` and
  `nmea` needed no Windows at all to show it.

The last is the cheapest and the most general: a defect that depends on a flag is tested
on both sides of the flag, for the answer and not for the defect.

## Process

- The order was right: `wide` first, as `stability` stands on it.
- A run of 200,000 exact problems takes seconds. It should have been my first act when I
  wrote the guide of `linalg`, before a word about what `nnls` returns.
- The coordinator's three conditions on the 128-bit fix (the size in the constraint, the
  same shape elsewhere, a line in each CHANGELOG) were better than what I had proposed.
  Without the first, `json` would have sent such a value on to `value(double)`.

## Inefficiency

- The first gate of five components failed on three document checks and passed everything
  else: two CHANGELOG notes that did not begin a line, and a generated page that was
  stale. `gate --only release,deps` takes 105 s and would have told me before.
- Two pauses fell into this branch, and the hand-back tool wanted a report at each, so the
  lead read interim reports that repeated one another.
- I started a run of 141 tests on two compilers (7 min 39 s) as one command. It was in the
  way of a pause two minutes later; one command for each compiler would have given way.

## Rework

- `split_header.py` moved ratchet entries to a new file and `source_lint.py --prune` then
  dropped them, as git did not know the file. I renamed the variables instead (G62).
- `divmod` through temporaries cost `to_chars` 134 bytes on gcc; `to_chars` calls the
  inner function now.
- `nnls` first took an overflow in a subproblem for a dependent column; `finite` of the
  subproblem is passed on now, and a test covers it.
- A script that ends in `echo "exit $?"` exits 0, so a run with two skipped tests was
  announced as completed. I read the log; a summary by exit code alone would have lied.

## The work product

- `finite` beside `full_rank` and `converged` makes three flags that a caller can forget.
  One `ok()` that holds all of them would be what most programs want; for 12m.
- `Int`'s operators are complete now, but `UInt` and `Int` still say each one apart.
- `holdover` pays 320 bytes on gcc for `divmod` being safe with its own operands. Its
  caller has no such overlap, so an inner function as in `to_chars` would give them back.

## Scripts and tools

- A check for casts to 64 bits, as above.
- `gate --changed --only release,deps` as the usual last step before a whole gate: it
  exists, and I did not think of it.
- A mutation run selected by "entries whose file this branch changed". `--since` takes in
  every entry that a build could affect, 90 of 91 for `json`; I computed the indices with
  a few lines of Python.

## Instructions

- `.claude/rules/tests.md` says how to choose an oracle, at length, and nothing on how to
  choose the data of a numeric routine.
- The skill for guides asks the author to run the programs. It does not ask for the
  program that a user would write *wrongly*, or with perfect data; the reader did both.

## Recommendations

- rule (`tests.md`): a numeric routine with a threshold, a rank decision or an iteration
  is tested on data that fit exactly with the answer chosen first, on dependent and nearly
  dependent input, with units far apart, and in every order; noise is an addition. The
  oracle is not the same library.
- script (`source_lint.py`): the cast check, with `sizeof(T) <= 8` as the way to satisfy
  it.
- code: `estimation`'s `ud_psd` first, then items 2 to 7 above, as a batch of its own.
- rule (`tests.md`): a function that returns through a reference gets a case in which the
  result is each of its operands.
- code: `ok()` on `linalg`'s results, for 12m.
