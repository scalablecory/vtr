# 0249: The time, where I am, and how good the answer is

- Status: proposed
- Date: 2026-12-24
- Phase: 12m (batch 8)
- Governs: none yet. When it is built: `libraries/time/` (the ten libraries below) and
  `platforms/rp2350-gpsdo-hat/`

## Context

Ten libraries deal with clocks: `nmea`, `timebase`, `servo`, `gpsdo`, `clocksim`,
`robust`, `stability`, `estimation`, `oscillator` and `hatproto`. Their arithmetic is
checked against independent computations. What a person meets first is another matter: a
squared error in seconds, `.q1 = 1e-24`, three arrays for one window, a sign to remember.

What the owner has said about them:

- 2026-12-12: "I want to develop a GPSDO HAT for a Raspberry Pi. It will use the code in
  this repo when possible." On its three signals: "ensemble clock VS steered OCXO vs GNSS
  raw -- i like that distinction". On the quartz: "i want to discipline the OCXO". The aim,
  as `plan/adhoc/gpsdo-hat.md` records it: one clock that is "something better than just
  picking the best clock". And: "the RP2350 will be running VTR."
- 2026-12-16, about hello-web's clock: "`clock.now()` should return RTC time until NTP
  time is available, but also return the 'quality' of the time it is returning"
  (decision 0108, A4).
- 2026-12-23, about all libraries: usage has "beautiful exciting UX with a confident
  flexibility and feature set", and APIs get better "from the perspetive of a shippable
  highly concise and understandable example" (`INTENT.md`).

Claude's reading: a time without its quality is half an answer, in these libraries as in
hello-web, and a GPSDO showcase is planned, so the program that keeps a clock has to be
one that a person can read. The single calls below are Claude's, from the frictions that
the guides of 12l list. The owner has not asked for them one by one.

Five defects came out of the reading. Scratch probes confirmed the first four; the last is
in the guide of `clocksim`:

- **One NaN ends the clock.** After the first lock, a pulse whose phase is a NaN goes
  through `gpsdo::discipline`'s tests, since each comparison with it is false. The
  steering is a NaN from then on, and the mode still says `lock`. `clock_ensemble` does the
  same. `pps_phase` makes such a phase, marked valid, of a correction that is a NaN. The
  HAT's firmware cannot get there: its correction is made of integers.
- **A knob forgets what it does.** Told one setting each second, with 0.01 ppm of noise,
  `efc_model` had the slope 18 to 28% too small after a day, and with the wrong sign after
  three days, in nine runs of nine.
- **`phase_noise` alone spoils the crystal's model.** It takes the differences between
  comparisons as independent. Their errors are not: each comparison is in two of them.
- **A plain history is twice as large as its guide says.** An entry of
  `stability::history<>` is 16 bytes and not 8: its three empty members are of one type, so
  each needs an address of its own. The day's record of the guide takes 524 KB, not 262.
- **The ninth outage is dropped without a word** (`clocksim`).

Bounds: decision 0032 stays (exact integers for what is counted, doubles for estimates,
TAI as Q64.64), and so do 0031, 0055, 0058 and 0086. A program that uses nothing of this
does not grow by a byte.

## Alternatives

- **Change the present classes in place.** `ntp`, `web-host`, the HAT's firmware and the
  tests with recorded numbers stand on them. New objects over the same arithmetic leave
  those numbers alone, and whoever needs the lower calls keeps them.
- **`std::chrono` for times**, as the plan's targets write them. No library header here
  uses it: decision 0015 has `vtr::time::duration`, made for a machine without an operating
  system. One spelling in the house is worth more than `30s`.
- **A unit library** (metres, volts, products of units). Four small types hold every
  mistake that the guides found. The rest would be for its own sake.
- **Only magnitudes with units, and the sign in a comment.** It leaves the mistake that
  costs most: NTP's offset is server minus clock, a servo's error is wanted minus
  measured, and `clocksim`'s phase is the reverse of both. A loop connected backwards runs
  away.
- **A third library for "receiver plus clock".** `nmea` is where a person with a receiver
  looks. The object is a header of its own there, so the firmware's integer path stays
  without floating point.
- **The noise of the quartz found out by the loop with one receiver.** One receiver shows
  the sum of its error and the quartz's. A name for the kind of quartz is honest;
  `characterizer` does the rest for three receivers or more.
- **A larger `bias_allowance` for everyone.** It hides small faults from those whose
  receiver is good (decision 0032, amendment). Item 8 finds the size instead.

## Decision

### Shared by all of them

- **1. Four types for what gets mixed up**, in `<vtr/timebase/units.hpp>`:

  | type | made by | read by |
  |---|---|---|
  | `fine_duration`, a time below a nanosecond too | `ns(2.1)`, `us`, `ms`, `s`, or a `time::duration` | `.ns()`, `.us()`, `.ms()`, `.seconds()` |
  | `offset`, how far a clock is from right | `ahead(ms(40))`, `behind(ms(40))` | `.ahead()`, `.behind()`, `.size()` |
  | `parts`, a fraction | `per_million(5)`, `per_billion(20)` | `.per_million()`, `.per_billion()` |
  | `rate`, how fast a clock runs | `fast(per_million(5))`, `slow(...)` | `.fast()`, `.slow()`, `.gained_in(time)` |

  An offset and a rate do not convert to a `double`, to each other or to a plain
  duration, so the direction is always in a word. `behind()` of a clock that is ahead is
  negative. Each type is one `double`. A frequency is an integer in a field that ends in
  `_hz`, as `max_hz` is for the buses. `timebase::ppb`, which makes an exact fraction for a
  `rate_map`, stays as it is; that is why the new makers have other names.
- **2. An answer carries its quality.** What tells a time or an offset also tells
  `good_to` or `within`, and says in words why there is none. Which it is, one standard
  deviation or 19 times in 20, is in the comment of each and in the guide, and it is 19
  times in 20 in every new object: people read "give or take" so.
- **3. An object owns its memory**, whose size is a template argument or fixed. None
  allocates. The table below has the sizes.
- **4. A number that is not one changes nothing and is counted.** Each new object refuses
  a NaN or an infinity, and tells how many. `discipline`, `clock_ensemble` and
  `pps_phase` get the same test, as a fix: with finite input each gives the same bits as
  before. A sample that is a NaN counts as no pulse.
- **5. A name from everyday language, and the paper's name beside it** in the comment and
  the guide: `steadiness` (the Allan deviation), `outliers` (the Hampel filter), `creep`
  (CUSUM), `clock_filter` (a Kalman filter of two states), `left_alone` (holdover).

### Where and when: `nmea`, `timebase`

- **6. `nmea::receiver`** in `<vtr/nmea/receiver.hpp>` takes the bytes and the machine's
  clock: `feed(bytes, now)`, which is true when it has learned something. `position(now)`
  gives degrees, height, speed and `within_metres`; `time(now)` gives UTC and `good_to`.
  Without an answer they say which: nothing has come yet, bytes but no sentence (a wrong
  speed of the port), no fix, or silent for so many seconds.
  - An answer is stale after `.keeps_for`, 5 s unless set. The time goes on for longer,
    because the machine's clock does: `good_to` grows by 100 parts in a million of the
    time since, or by what the program says of its clock.
  - `within_metres` is from GST where the receiver sends it. Otherwise it is HDOP times
    5 m and marked as reckoned.
  - A sentence comes some tenths of a second after its second, so the time is good to one
    second. `pulse(at)`, called with the moment of the receiver's pulse, makes it as good
    as that moment was caught, 1 ms unless the program knows better.
  - `released`, a date that the program was built on, has no default. It repairs the date
    of a receiver whose week count has started again, which is older by 1024 weeks.
  - A step that is not the clock's is told once, as `jumped()`. The object cannot know
    which side is right: a receiver just switched on may not know the leap seconds yet.
- **7. Around it:** `nmea::decode<gga>(sentence)`; `degrees(coordinate)` in a header of
  its own; decoders for VTG, GLL, GST and TXT, which `receiver` uses or people ask for
  first, in the fuzz target as the others are; `timebase::civil(utc)` with `hour`,
  `minute`, `second`, and `timebase::format(utc, {.digits, .minutes_east})`, whose text is
  in the returned object. A leap second prints as `23:59:60`.

### A clock that follows a receiver: `servo`, `gpsdo`

- **8. `gpsdo::clock`** in `<vtr/gpsdo/clock.hpp>` is the ordinary case whole: a timer
  that catches the pulse, a quartz, a DAC.
  - *What it is told:* the kind of quartz by name (`gpsdo::quartz::ovenized`, `tcxo`), the
    receiver's jitter as its data sheet has it, the timer's `_hz`, and the DAC's range and
    pull. None of the four has a default.
  - *What it does:* `second({.caught, .correction, .name, .celsius}, set)` once a second,
    with or without a pulse. `set` gets the DAC's code. It returns nothing, or `false`
    when the DAC did not take it, so the clock always knows what was really done and no
    caller reports back.
  - *What it finds out:* how the knob pulls, while it closes in; the steps of its own
    timer, which it knows from the frequency; and how large an error of the receiver is
    that lasts. For this it multiplies each surprise by the one four seconds before and
    averages over four hours; errors that are independent cancel in that and lasting ones
    do not. `status().lasting` reports it.
  - *What it tells:* `status()` with the mode, `good_to`, the last event in words, how
    near the DAC is to its end; `after(time)`, how far off it would be if GPS went now;
    `time_at(count)`, the time of any count of its timer, for a time stamp.
  - *When the receiver goes away* it goes on, with the ageing that it learned, and
    `good_to` grows. *When the pulse jumps* it is left out for a minute, and followed at
    5 ns a second if it stays; `phase_sample::jumped`, for a receiver that says so itself,
    leaves it out at once. *When only the number of the second is wrong* the pulse is
    still good, and the steering uses it. The name changes after 60 seconds that agree
    with each other, and the event says so.
  - The loop below it keeps its calls. `discipline::update(seen, set)` spares
    `applied()`, and `gpsdo::receiver{.jitter = ns(2.1)}` the square, for the ensembles.
- **9. `servo::clock_steering`** takes `{.time_constant, .at_most}` and an `offset`, so it
  cannot be connected backwards. `at_limit_for()` tells for how long it has pulled as
  hard as it may, and `refused()` counts. `servo::controller` is the same for a valve or a
  motor, with the `effect` of its output in the configuration.
- **10. `servo::knob`** is `efc_model` with a memory that lasts. A new measurement changes
  what it says something about, the level, and the slope only as far as the settings
  differ. `servo::between_steps` takes `next(3.1)`.

### On a desk: `clocksim`

- **11. Kinds by name:** `clocksim::watch_crystal`, `plain_crystal`, `tcxo`, `ocxo`. Each
  number names its source in the header. A number that no data sheet gives says so and is
  an order of magnitude. `clock.step(time, {.steered, .celsius, .code})`; `run(time)` for
  long times; `offset()` beside `phase()`.
- **12. `clocksim::bench`** in `<vtr/clocksim/bench.hpp>`: a quartz, a receiver that sends
  its sentences as bytes, a pulse, a timer and a DAC, with the calls of a board. Its
  receiver can be silent, jump, miscount its seconds, announce a leap second, and have an
  error that lasts. `truth()` is what no board has.
- **13. Outages** are `{.from, .lasting, .every}`, so one entry is one each month for good.
  `add_outage` returns whether it was kept, and the compiler insists on a look.

### Readings and records: `robust`, `stability`, `estimation`, `oscillator`

- **14. `robust::outliers<31>`** is one object that takes a `double`: `add(reading)` is
  true for one that cannot be, `{.sigmas, .step}`. Every reading goes into its window, the
  refused ones too, which the guide has to warn about today. `robust::creep` takes the
  usual value and the spread, numbers its readings itself and passes over a hole.
- **15. `stability::steadiness<10'000>`**, for spans up to that many readings, takes
  offsets. `table()` gives a line for each of 1, 10, 100, ... with the deviation and the
  range that holds it 19 times in 20; it finds the kind of the noise for that itself.
  `skip()` is a hole: a difference that would need the missing reading is left out, and no
  other. The value of a record without a hole is today's `adev`, to the bit, for readings
  in whole picoseconds. `left_alone<14'400, 3600>`, the longest time alone and the time it
  learns before, is the same over `holdover`. In the present `holdover`, a history that is
  too small says `history_too_small`, and `reset` comes. The plain entry becomes 8 bytes.
- **16. `estimation::clock_filter`** is made of a kind of clock and two bounds. `add` tells
  what became of a reading: used, left out, or that the filter started again, because
  eight in a row were left out and they cannot all be wrong. A bound of zero stops the
  program at the start, as an ensemble's bad configuration does, instead of a `bool`.
- **17. `oscillator::crystal`** learns a crystal's curve from the offsets themselves, so
  `compared_to` can be set alone. `predict` gives a rate, `within`, and whether it has
  seen that temperature. `oscillator::steadiest<2>` chooses, with one statistic for each
  oscillator, at the span that it is told in seconds.

### The HAT: `hatproto`, the firmware

- **18. `hatproto`:** `frame->as<epoch>()` with an error that tells another kind from a
  damaged record; `scaled_ns` becomes a type with `.ns()` and the same eight bytes on the
  wire; `text_reader` for `$PVTRT`, `$PVTRS` and `$PVTRX`, with a fuzz target; and two
  programs for the Pi, `hatproto_watch` and `hatproto_say`, that read standard input and
  write standard output, so that they need no code for a port.
- **19. The firmware** keeps its two DACs, its converters and its integer path. It takes
  `decode<T>`, the type of item 18 and `update(seen, set)`, and nothing that adds floating
  point to the path of the sentences. `gpsdo::clock` is not for it: it is for one DAC and
  one timer.

### What each keeps in memory

| | bytes, estimated | grows with |
|---|---|---|
| `nmea::receiver` | 400 | the longest sentence |
| `gpsdo::clock` | 4900, of which `discipline` 4232 | nothing |
| the search for a lasting error in it | 60 | nothing |
| `outliers<31>` | 800 | the window |
| `steadiness<10'000>` | 263,000 | twice the longest span, to a power of two |
| `left_alone<14'400, 3600>` | 1,312,000 | both, together, to a power of two |
| `steadiest<2>` over 16 s | 33,000; two of today's are 134,000 | the oscillators, the window |
| `clock_filter`, `crystal` | 200, 400 | nothing |

`steadiness` and `left_alone` are for a `static`, and their comments say so.

### Side by side

| | `nmea::receiver` | `gpsdo::clock` | `clock_steering` | `steadiness` | `clock_filter` |
|---|---|---|---|---|---|
| nothing received yet | says so, in words | `warmup`, "no pulse yet"; the DAC stays in the middle | output 0 | "too few" for each span | the bounds that it was given |
| a gap | the position goes stale after 5 s; the time goes on, less and less sure | `on its own` after 5 s, `good_to` grows | the last rate holds; the time since is an argument | `skip()`: three terms of each span are lost for one hole | `pass()`: `within` grows |
| a leap second | 23:59:60 is a moment of its own; the time in TAI does not move | nothing: it counts in TAI | nothing | nothing | the caller's offset has it, or not |
| a leap second that the program's table does not know | right in UTC; a step of 1 s in TAI, told as `jumped()` | the pulse goes on; the name changes after 60 s, with an event | nothing | nothing | started again, if the offset has it |
| a jump of the source | told once, and followed | left out for a minute, then followed at 5 ns/s | steers to it, no faster than `at_most` | one wild term for each span; `outliers` before it takes a single one out | left out seven times, and at the eighth it starts again |
| a receiver wrong by a second | told as `jumped()` if it was right before; from the start nobody can tell | the pulse is used; the name changes after 60 s | as a jump | as a jump | as a jump |
| a counter that wraps | does not count | taken up, for any gap in which the quartz moves by less than half a turn | does not count | does not count | does not count |
| a NaN | a coordinate is digits, so there is none | counted, as no pulse; a NaN temperature is not used | counted; the last rate holds | counted, as a hole | counted; left out |
| time that goes back | refused and counted | seconds are counted by its calls | a negative time is refused | does not know time | refused and counted |

### How the numbers are checked

- The present functions keep their tests, and those that get the NaN's test are compared
  with the old code's over a day of finite input, every output, bit by bit.
- `steadiness` with holes: against `tests/reference.py`, which computes from the
  definition with Python's fractions and leaves out the same terms. Its ranges: against
  counts over 1000 made-up records of each kind of noise.
- `format` and `civil`: against Python's `datetime` for every day from 1972 to 2100 and
  around every leap second. `within_metres` and `good_to`: by counts on the bench.
- `clock_filter` and `crystal`: against the same recursion in `mpmath` with 50 digits, and
  by how often the truth was within what they claim.
- `gpsdo::clock`: against `discipline` on the same pulses, and the table of decision
  0032's amendment again with what it finds out by itself.

### In two parts

**Part one: the time itself.** Items 1 to 13 and 19: `timebase`, `nmea`, `servo`, `gpsdo`,
`clocksim`, the defects, and the firmware. It goes first, because every other library
takes its units, and because it is what the owner spoke of. In this order, each able to
land by itself: the units and the fix for the NaN; `nmea::receiver`; `clocksim`; `servo`;
`gpsdo::clock`. If it is too much, the cut is before `servo`.

**Part two: what readings tell.** Items 14 to 18: `robust`, `stability`, `estimation`,
`oscillator`, `hatproto`.

### Not now

| | why, and what it would take |
|---|---|
| an extended filter in `estimation`, for things that turn | no program in the tree needs one. The first that does brings its test |
| the ensemble as one object with names | its configuration needs a word on which receivers share a fault, and the HAT is its only user. It gets `.jitter` |
| time zones with their rules | a table that changes several times a year. A fixed offset is what a program can know |
| one `quality` type for these libraries and hello-web's clock | `web::wall_time` and `ntp` are the Linux lead's. The words are chosen to fit, and joining them is a proposal for him |
| the outputs of the HAT (item L6 of its plan) | unmerged work on a branch of its own |

## Consequences

A first program for a clock names four things that are on data sheets. The new objects cost
their users the memory above and a layer to read. There are two ways to each result, and
the guides show the new one first and the lower one under a heading of its own.

A loop that finds a lasting error by itself is slower to see a slow lie of a receiver that
has one: see the evidence. The guide has to say so, and `status().lasting` lets a program
warn. One receiver cannot be checked against itself; two or more remain the answer.

`servo`, `nmea`, `clocksim`, `robust` and the others get a dependency on `timebase`, for a
header of four types; `clocksim`'s bench needs `nmea` as well.

We revisit item 8's four seconds and four hours when a real receiver's record exists
(phase 15), and the names of item 11 with the first real oscillator.

## Evidence

Scratch probes on this branch, GCC 14, simulated clocks (`clocksim`), before any source.

**The lasting error.** A receiver with 2 ns of independent error, told as 2.1, and one that
lasts besides. Refusals a day, 6 runs of 5 days each:

| the lasting error | told nothing | told three times it | finds it out | what it found | worst error, told and finding |
|---|---|---|---|---|---|
| none | 0 | 0 | 0 | 0.08 ns | 0.5, 0.5 ns |
| 0.5 ns over 100 s | 13.6 | 0 | 0 | 0.45 ns | 1.0, 1.0 ns |
| 1 ns over 10 s | 83.9 | 0 | 0 | 0.81 ns | 0.8, 0.8 ns |
| 1 ns over 100 s | 93.4 | 0 | 0 | 0.91 ns | 1.8, 1.8 ns |
| 1 ns over 1000 s | 25.3 | 0 | 0 | 0.65 ns | 3.6, 3.6 ns |
| 3 ns over 1000 s | 110 | 0 | 0.07 | 2.1 ns | 10.8, 13.1 ns |

What it costs when the receiver goes wrong after 12 hours. Seconds until it is refused,
the median of 21 runs and the slowest in brackets:

| | a good receiver, today | a good receiver, finding | 1 ns that lasts 100 s, finding |
|---|---|---|---|
| drifts by 1 ns/s | 13 (15) | 13 (15) | 15 (17) |
| 0.1 ns/s | 41 (45) | 43 (52) | 73 (97) |
| 0.01 ns/s | 195 (233) | 230 (313) | 625 (1211), and in 2 of 21 not in five hours, up to 181 ns off |
| jumps by 2 ns | 42 (63) | 57 (204) | never |
| by 5 ns | 12 (20) | 14 (23) | 44 (376), and in 2 of 21 never |
| by 20 ns | 4 (4) | 4 (4) | 4 (4) |

**The knob.** Nine runs, learned at five settings and then told one each second, noise of
0.01 ppm. The slope over the true one: at the start both 0.97 to 1.00; after a day
`efc_model` 0.72 to 0.82, and after three days -9 to -46. The new rule keeps 0.97 to 1.00
for 30 days, and follows an ageing of 1 part in 10^9 a day to 0.25 parts in 10^9.

**The crystal.** 200 made-up crystals, a week of comparisons each ten minutes. The error at
5 C that 19 of 20 stayed within, in seconds a day:

| comparisons good to, temperatures seen | today's defaults | `phase_noise` set | new | right within its claim, of 1200 |
|---|---|---|---|---|
| 1 ms, 9 to 25 C | 0.005 | 0.411 | 0.004 | 1133 (94%) |
| 1 ms, a cellar at 12 C | 1.54 | 0.90 | 0.09 | 1200 |
| 50 ms, 9 to 25 C | 0.25 | 1.33 | 0.20 | 1135 (95%) |
| 50 ms, a cellar | 76 | 1.03 | 0.76 | 1155 (96%) |

**The firmware before**, `gpsdo_hat_fw` on qemu-cortex-m at ba89e06cb: 71,728 bytes of
code, 13,536 of constants, 54,880 of data and zeroed data besides the stack. Its README
says 66.2 and 13.5 KiB, which is out of date. The same figures, and `gpsdo_hat_bench`'s time
for one second in a quiet window, are taken before the first commit of source and after the
last. Not measured yet: the new objects' memory (the table above adds up today's parts, on
64 bits), and what `gpsdo::clock` costs a small chip each second.
