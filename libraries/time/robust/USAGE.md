# robust: measurements from sensors that lie now and then

A thermometer with a loose cable says 85 degrees, in a freezer. One such reading in a day
and the average is wrong; one such reading in a loop and the compressor runs all night. A
fixed limit helps until the day when the right value is outside it.

This library looks at how the readings themselves behave. It throws out the one that does
not belong. It finds the opposite too: a change so small that every single reading still
looks normal. And it tells you the time that 99 of 100 visitors waited, without a list of
the visits. Each takes a reading at a time and allocates nothing.

![Power readings that all look alike; a line marks where a rise of 12 W was found, 13 minutes after it began](examples/robust_creep.svg)

## A first program

<!-- example: examples/robust_first.cpp -->
```cpp
```

<!-- output: examples/robust_first.out -->
```text
```

`add` compares a reading with the middle one of the last 31, and with how far the readings
usually are from it. 15 of the 31 can be nonsense and the middle is still among the real
readings, which an average cannot offer. So the four wrong minutes in a row are found as
well, and the freezer's own ups and downs pass.

10 is the number to choose, in standard deviations: only what is far out is refused. With 3
you would rather lose a good reading, about one in a hundred, than keep a bad one. `step` is
the smallest change that the sensor can show. Both have to be given: if one of them is
missing, the program stops at the start. Link `vtr::robust`.

What stays wrong for more than 15 readings looks like a real change, and is believed: of
an hour at 85 C, 44 minutes would have passed. A value that the sensor only shows when it
is broken is better refused by name, before this.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Find a change that no reading shows

Look at the picture without the line: is there anything at minute 300? The machine draws
12 watts more from there on, about as much as its readings jump about anyway. Each is
nothing special. That they keep being high is.

<!-- example: examples/robust_creep.cpp#creep -->
```cpp
```

It adds up how far the readings are above the usual value, forgets half a spread each
time, and calls when the sum passes 8 spreads; a second sum does the same for readings
below. The spread is one standard deviation. What it returns says by how much the readings
are off, with a minus if they are lower, and how many readings ago that began. `creep` is in
`vtr/robust/creep.hpp`.

With a sum of 8 it calls without a reason about once in 9,000 readings, six days of
minutes, and finds a shift of one spread in 16 on average; with 5 (`.call = 5`) it takes
10, and calls for nothing once in 500. That is for readings that do not follow the one
before. Where they do, it calls far more often: once in 500 already for a sum of 8 and a
correlation of 0.3 from one to the next. So try it on a good week first, or count as
`examples/robust_rates.cpp` did for these numbers. After a call it begins again from zero,
so a change that stays is reported again and again.

You need to know the usual value and the spread. Take them from a time when all was well,
with a `weighted_moments normal` from `vtr/robust/moments.hpp`: `normal.add(watts)` for
each, then `normal.mean()`, and the square root of `normal.variance()`. (`exact_moments`
beside it is for integers, and drops what is behind the point.) They stay as they are from
then on, so a thermostat that somebody turns is an alarm too.

What `outliers` throws out should not get here: one wild reading is enough for a call.

## Ask for the slowest hundredth, and keep nothing

The average waiting time is a time that hardly anybody waits. Ask instead what half of
the visitors had, and what the unlucky ones got:

<!-- example: examples/robust_slow.cpp#slow -->
```cpp
```

<!-- output: examples/robust_slow.out -->
```text
```

A hundred thousand times went by, and each `p2_quantile` (`vtr/robust/quantile.hpp`) kept
176 bytes. It is an estimate, and here a very good one. For the slowest hundredth it needs
some thousands of values: of 200 tries with times like these, the worst was 44% off after
1000 of them, 8% after 3000, and 2% after 10,000. Nor is it good where the times grow as
the day goes on, or come in separate heaps with nothing between them. For the last word,
sort.

## When it goes wrong

**It refuses good readings after a real change.** Half a window of them, and then it has
learned that the world has changed:

<!-- example: examples/robust_trouble.cpp#moved -->
```cpp
```

**It refuses a reading that is nearly the same.** When more than half of the window is the
same reading, the usual distance is zero, and `step` is taken in its place. If the step you
give is smaller than the sensor's, its second step after a quiet time is refused:

<!-- example: examples/robust_trouble.cpp#still -->
```cpp
```

**A sensor answers with something that is no number.** `outliers` says of a NaN or an
infinity that it cannot be, `creep` passes over it, and neither keeps it. Both count them.
Look at `not_numbers()` now and then: a sensor that says nothing else has no change to find.

<!-- example: examples/robust_trouble.cpp#hole -->
```cpp
```

<!-- output: examples/robust_trouble.out -->
```text
```

A `p2_quantile` and a `weighted_moments` do not look: from the first NaN on there is no
sensible answer, and nothing reports it. Check before you add. And the first three readings
are never refused by `outliers`, as there is too little to compare them with.

## Testing your program

Put wrong readings into good ones, and count both mistakes, not only the one that you
thought of:

<!-- example: examples/robust_trouble.cpp#count -->
```cpp
```

The last two lines of the output above are the result. All the false alarms came while the
window was still filling: three readings that happen to be alike say little about the
fourth. Where that matters, ask `full()` first.

## Where it stands

Grade: **shippable**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

The methods are the well-known ones, tested against their definitions and by counting. This
project's GPS-disciplined oscillator uses `cusum`, the part beneath `creep`, to notice when a
time source has begun to drift away. Such parts stay for programs like it:
`rolling_window` and `hampel` with exact integers, in memory of your own, and `cusum` for
numbers that you have divided by their spread yourself.

It does not find a change of the spread, only one of the level.
