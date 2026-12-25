# 0249: The time, where I am, and how good the answer is

- Status: auto-accepted (built 2026-12-24; the PC lead agreed to it before)
- Date: 2026-12-24
- Phase: 12m (batch 8)
- Governs: `libraries/time/` (the ten libraries below), `platforms/rp2350-gpsdo-hat/`,
  `tests/freestanding/`

## Context

Ten libraries deal with clocks: `nmea`, `timebase`, `servo`, `gpsdo`, `clocksim`,
`robust`, `stability`, `estimation`, `oscillator` and `hatproto`. Their arithmetic is
checked against independent computations. What a person meets first is another matter: a
squared error in seconds, `.q1 = 1e-24`, three arrays for one window, a sign to remember.

What the owner has said about them:

- 2026-12-12: "I want to develop a GPSDO HAT for a Raspberry Pi. It will use the code in
  this repo when possible." On its three signals: "ensemble clock VS steered OCXO vs GNSS
  raw -- i like that distinction". On the quartz: "i want to discipline the OCXO". The
  aim, as `plan/adhoc/gpsdo-hat.md` records it: one clock that is "something better than
  just picking the best clock". And: "the RP2350 will be running VTR."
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
  steering is a NaN from then on, and the mode still says `lock`. `clock_ensemble` does
  the same. `pps_phase` makes such a phase, marked valid, of a correction that is a NaN.
  The HAT's firmware cannot get there: its correction is made of integers.
- **A knob forgets what it does.** Told one setting each second, with 0.01 ppm of noise,
  `efc_model` had the slope 18 to 28% too small after a day, and with the wrong sign after
  three days, in nine runs of nine.
- **`phase_noise` alone spoils the crystal's model.** It takes the differences between
  comparisons as independent. Their errors are not: each comparison is in two of them.
- **A plain history is twice as large as its guide says.** An entry of
  `stability::history<>` is 16 bytes and not 8: its three empty members are of one type,
  so each needs an address of its own. The day's record of the guide takes 524 KB,
  not 262.
- **The ninth outage is dropped without a word** (`clocksim`).

Bounds: decision 0032 stays (exact integers for what is counted, doubles for estimates,
TAI as Q64.64), and so do 0031, 0055, 0058 and 0086. A program that uses nothing of this
does not grow by a byte.

## Alternatives

- **Change the present classes in place.** `ntp`, `web-host`, the HAT's firmware and the
  tests with recorded numbers stand on them. New objects over the same arithmetic leave
  those numbers alone, and whoever needs the lower calls keeps them.
- **`std::chrono` for times**, as the plan's targets write them. No library header here
  uses it: decision 0015 has `vtr::time::duration`, made for a machine without an
  operating system. One spelling in the house is worth more than `30s`.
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

  A program writes a time in one way, `s(60)`, `ms(5)`, `ns(2.1)`: wherever a new object
  takes a time, it takes a `fine_duration`. A `time::duration` converts to it, for the
  programs that have one. An offset and a rate do not convert to a `double`, to each other
  or to a plain duration, so the direction is always in a word. A field that has no right
  default is a `required<T>`: leaving it out does not compile. `behind()` of a clock that
  is ahead is negative. Each type is one `double`. A frequency is an integer in a field
  that ends in `_hz`, as `max_hz` is for the buses. `timebase::ppb`, which makes an exact
  fraction for a `rate_map`, stays as it is; that is why the new makers have other names.
- **2. An answer carries its quality, and the figure is a promise.** What tells a time or
  an offset also tells `good_to` or `within`, and says in words why there is none. The
  truth is within the figure at least 19 times in 20, because people read "give or take"
  so. The section "What good to means" says what each figure is measured against, what is
  in it, and how the promise is counted.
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
  - `within_metres` is from GST where the receiver sends it: twice the root of the sum of
    the squares of its two errors. Otherwise it is HDOP times 10 m, for an error of 5 m
    (one standard deviation) in the distance to each satellite, and marked as reckoned.
    Until the receiver has told its HDOP, 5 is taken. To both comes the way that it can
    have gone since the second of its sentence, where it tells its speed.
  - A sentence comes some tenths of a second after its second, so the time is good to one
    second. `pulse(at, {.caught_within = us(5)})`, called with the moment of the
    receiver's pulse, makes it as good as the program says that it caught it; there is no
    default.
  - `second(now)` is the second that the newest sentences stand for, in TAI: the name of
    the pulse before them. After one second there is none, so that a receiver that stops
    does not name the next pulse too.
  - `released`, a date that the program was built on, has no default. It repairs the date
    of a receiver whose week count has started again, which is older by 1024 weeks.
  - When a sentence disagrees with the time that the object had, it keeps its time, and
    `good_to` covers both. After ten sentences that agree with each other it takes theirs,
    and `jumped()` tells of it once.
  - A receiver just switched on may not know the leap seconds: its UTC can be off by some
    seconds and step later. Until they are known, `good_to` for UTC has 3 s more. They are
    known when `$PSTMUTC` says that they are valid, after 12.5 minutes with a fix, which
    is how long GPS takes to send them once, or when the program says so.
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
    do not. `status().lasting` reports it. The loop allows the smaller of what it finds
    now and what it had found an hour ago, so that a receiver that begins to lie does not
    teach it to believe the lie. A program that knows the size says `.lasting = ns(1)`,
    and then nothing is searched. A quartz can find it only if it is steadier than the
    pulses for five minutes or more. A TCXO is not: the filter follows the lasting error,
    and no surprise is left of it. There the clock always takes it to be as large as the
    jitter.
  - *What it tells:* `status()` with the mode, `good_to`, the last event in words, how
    near the DAC is to its end, and `blind_below`, the size of a jump that it cannot see
    now ("cannot see a jump under 18 ns"): what is allowed for the lasting error and the
    timer's step, and five deviations, where a single pulse is refused. The filter takes
    up a smaller jump before the monitor is sure of it: of 12 jumps of 10 ns one was
    noticed, of 12 ns all. `after(time)`, how far off it would be if GPS went now;
    `time_at(count)`, the time of any count of its timer, for a time stamp.
  - *When the receiver goes away* it goes on, with the ageing that it learned, and
    `good_to` grows. *When the pulse jumps* it is left out for a minute, and followed at 5
    ns a second if it stays. (A `jumped` in the reading, for a receiver that says so
    itself, is not built: no receiver in the tree reports it, and a jump beyond
    `blind_below` is refused at its first pulse anyway.) *When only the number of the
    second is wrong* the pulse is still good, and the steering uses it. The name changes
    after 60 seconds that agree with each other, and the event says so.
  - *The kinds of quartz* are what a cheap part of the name keeps, and not a good one:

    | | at 1 s | in the long run | from |
    |---|---|---|---|
    | `ovenized` | 5e-11 | 5e-12 at 1000 s | the specification of the HAT's OSC5A2B02 and the HAT's budget, `design/hardware/gpsdo-hat.md` |
    | `tcxo` | 1e-10 | 8e-11 at 10 s, growing | Connor-Winfield's TB series (at most) and Rakon's RTN5032A, in the HAT's research notes, `r3-timing-silicon.md` |

    `quartz::data_sheet({.at_1_s = 1e-12, .at_1000_s = 1e-12})` takes the part's own
    numbers, in the way that data sheets print them (the Allan deviation).
  - The loop below it keeps its calls. An `update(seen, set)` that spares `applied()` is
    not built: with `clock` there, only a program that wants the parts calls the loop.
- **20. The three times apart: `gpsdo::ensemble_clock`**, in
  `<vtr/gpsdo/ensemble_clock.hpp>`, is `clock_ensemble` in the same words, and it is the
  owner's own clock: "ensemble clock VS steered OCXO vs GNSS raw", as something better
  than picking the best of them. (`gpsdo::ensemble` is taken: the filter of two quartzes.)
  - *What it is told:* a list of `gpsdo::receiver{.jitter = ns(5)}` and
    `gpsdo::second_clock{.quartz = quartz::tcxo, .jitter = ps(40)}`. No square, no `q1`.
    Which quartz they are all read against, the `clock` that it is given knows.
  - *Which receivers fail together* is a word that they share: `.under("roof")` on two of
    them says that they hear the same satellites, so that their agreement proves little.
    The error that they have in common is `.together`, a time. The words are compared when
    the object is made and not kept.
  - *What it does:* `second(clock, seen)` once a second, after the `gpsdo::clock` that
    steers the quartz. `seen` has one `clock_reading` for each member, the clock's own
    receiver too if it is one: the clock may follow a receiver that is not in the list.
    The steering it takes from the clock.
  - *What it tells:* `times()`, with `.ensemble`, `.quartz` and `.receiver`: how far each
    is from the time that this object holds for true, each with its `good_to`. And who is
    to blame when one is off, by its place in the list, with `describe`.
  - *A lasting error* goes into the variance of each pulse, as in `clock`, and once for
    all who share a sky. As a state of the filter it was worse both ways that were tried:
    one for each sky held the promise 84.9% of the time at 3 ns, one for each receiver
    held it but was 1.65 ns off on a plain day, where this is 0.47.
  - *Who was found wrong*, while another receiver was right, has no say until its mean
    over a minute agrees with the rest. `clock_ensemble` takes it back at its new place
    after a minute; with a receiver that drifts by 0.02 ns/s the promise then held 70.6%
    of the time, and now 98.9%. When nobody else is left the ensemble grows unsure, and
    believes that one again when its error is no more than that.
  - *Two receivers* that drift apart are told apart by the quartz, if its data sheet
    allows it: of each receiver we compare how far the quartz went against it in the last
    1, 2, 4, ... 32 minutes with the stretch before. The one is named if the two differ by
    six standard deviations of what the quartz does by itself. Otherwise `fault()` is
    `blame::either`, both keep their say, and `good_to` has half of what lies between them
    as one more standard deviation. Before, the filter's own test gave a name, and with
    an ovenized quartz it was wrong in 10 of 24 days at 0.03 ns/s and 17 of 24 at 0.01;
    with a TCXO in 12 of 24 at 1 ns/s, and `good_to` held there 31% to 57% of the time.
    Now none of 576 days (12 rates from no drift to a jump of 100 ns, both kinds of
    quartz) has a wrong name, and it holds 98.6% or more in each row. An ovenized quartz
    names the right one in 24 of 24 days at 0.05, 0.1 and 0.3 ns/s; a TCXO names only what
    jumps. (Considered: never to give a name. The quartz can do better, and the ensemble
    with it: 6 ns off at worst at 0.1 ns/s, not 30.) The guide still asks for three.
- **9. `servo::clock_steering`** takes `{.time_constant, .at_most}` and an `offset`, so it
  cannot be connected backwards. `at_limit_for()` tells for how long it has pulled as
  hard as it may, and `refused()` counts. `servo::controller` is the same for a valve or a
  motor, with the `effect` of its output in the configuration. Neither is
  `pi_controller` inside: that one forgets what it learned after one wild error, because
  its integrator is made to fit the clipped output. The new loops learn nothing outwards
  while they are at a limit. The firmware's loop stays as it is.
- **10. `servo::knob`** is `efc_model` with a memory that lasts. A new measurement changes
  what it says something about, the level, and the slope only as far as the settings
  differ. `servo::between_steps` takes `next(3.1)`.

### On a desk: `clocksim`

- **11. Kinds by name:** `clocksim::quartz::watch_crystal`, `plain_crystal`, `tcxo`,
  `ocxo`. Each number names its source in the header. A number that no data sheet gives
  says so and is an order of magnitude. `clock.step(time, {.steered, .celsius, .code})`;
  `run(time)` for long times; `offset()` beside `phase()`.
- **12. `clocksim::bench`** in `<vtr/clocksim/bench.hpp>`: a quartz, a receiver that sends
  its sentences as bytes, a pulse, a timer and a DAC, with the calls of a board. Its
  receiver can lose the sky, jump, miscount its seconds, meet a leap second, and have an
  error that lasts. No board has `truth()`, the true time, and `off(said)`, how wrong a
  clock is that says `said` for the timer's count.
- **13. Outages** are `{.from, .lasting, .every}`, so one entry is one each month for
  good. `add_outage` returns whether it was kept, and the compiler insists on a look.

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
  learns before, is the same over `holdover`. Its times alone stand in the configuration,
  `.after`, and not in `table()`, which the proposal had: at each of them a reading is
  compared with what was learned that long ago, and the record is not kept to go back to.
  In the present `holdover`, a history that is too small says `history_too_small`, and
  `reset` comes. The plain entry becomes 8 bytes.
- **16. `estimation::clock_filter`** is made of a kind of clock and two bounds. `add`
  tells what became of a reading: used, left out, or that the filter started again,
  because eight in a row were left out and they cannot all be wrong. A bound of zero stops
  the program at the start, as an ensemble's bad configuration does, instead of a `bool`.
  A reading says how good it is with `.jitter`, one standard deviation, the word that
  `gpsdo` has for it (the proposal's `.give_or_take` was a second word for one thing).
- **17. `oscillator::crystal`** learns a crystal's curve from the offsets themselves, so
  `compared_to` can be set alone. `predict` gives a rate, `within`, and whether it has
  seen that temperature. The configuration has the thermometer's jitter too, 0.1 K if the
  program says nothing: in a cellar that is always as warm, the jitter looks like a
  temperature that changes and a rate that does not, and without it the model was sure and
  wrong (the evidence). `oscillator::steadiest<2>` chooses, with one statistic for each
  oscillator, at the span that it is told in seconds.

### The HAT: `hatproto`, the firmware

- **18. `hatproto`:** `frame->as<epoch>()` with an error that tells another kind from a
  damaged record; the fields stay the wire's integers, and functions beside them say them
  in units (`second->gnss_pulse()`, `good_to()`, `time()`), so that the firmware's integer
  path does not change (built so; the proposal was a type in place of `scaled_ns`);
  `text_reader` for `$PVTRT`, `$PVTRS`, `$PVTRX` and the board's answers, on `nmea`'s
  framer, which takes only a line that is spelled as the board spells it; and two programs
  for the Pi, `hatproto_watch` and `hatproto_say`, that read standard input and write
  standard output, so that they need no code for a port. The wire has one standard
  deviation. The records' `good_to()` gives 19 times in 20, and the raw field gets "sigma"
  into its name. `hatproto_watch` prints what the owner asked for by name, "PPS was at
  your clock X" (`$PVTRX`).
- **19. The firmware** keeps its two DACs, its converters and its integer path. Of item 18
  it takes the fields' names and no code: it writes records, and the Pi reads them. It
  sends `$PVTRX` each second, and answers the Pi's commands. The count is the one at which
  the second began, not the one at the pulse of an output: that pulse is late or early by
  an offset which the board tells anyway, and one instant serves every pulse. A count is
  told only without doubt: after a gap it begins again at 0, and a guess of the cycles
  that were missed is never made. A new delay is told to the loop as a zero that moved, so
  that it blames nobody (the alternative, to let it follow as after a jump of the
  receiver, leaves the clock without pulses for the time of the doubt). `gpsdo::clock` is
  not for it: it is for one DAC and one timer. Its twin holds the promise: the truth lies
  within the `good_to()` that the host reads 95 times in 100 or more.

### What "good to" means

| the figure | against | what is in it |
|---|---|---|
| `nmea::receiver`, `time().good_to` | UTC | how late a sentence comes (1 s) or how well the pulse was caught; the machine's clock since then; both sides of a disagreement; 3 s until the leap seconds are known |
| `within_metres` | the true place | the receiver's own estimate, or HDOP times 10 m |
| `gpsdo::clock`, `status().good_to` | the receiver's pulse without its jitter | twice the filter's spread; twice the lasting error that it found, was told, or may still have; the distance still to go after a jump |
| `after(time)` | the same | the same, and what the quartz of that name may do alone |
| `gpsdo::ensemble_clock`, each of `times()` | the mean of the receivers, after the words that they share | twice the spread of that time, and of the errors that last |
| `clock_filter`, `within()` | the source of the readings | twice the filter's spread |
| `crystal`, `predict().within` | the true rate | twice the spread, the quartz's wander in it |
| the HAT's records, `good_to()` | the time scale of the receiver | twice what the board sends |

Before four hours are over, a lasting error is not known. Until then `good_to` of the
clock has one as large as the receiver's jitter, less and less as the search goes on, or
`.lasting` where the program tells it.

What a clock with one receiver cannot promise stands in one sentence in the comment, in
`describe` and in the guide: it is as good as the receiver is, and a receiver that drifts
slowly takes the clock with it. The antenna's cable is in it too, 5 ns for each metre,
unless `.cable` says so.

The promise is counted on the bench, for each object and each row that it can meet: a
normal day; the recovery after an outage; a jump that is followed; a lasting error of 1
and of 3 ns; a quartz at the good and at the bad end of its name, and one worse than it;
one hour and eight hours alone; the first hour; leap seconds unknown. The bench's kinds of
quartz are numbers of their own, not the clock's. A row has 95 of 100 or more, or the
guide says what the figure does not cover.

### What each keeps in memory

Measured with GCC 14 on a 64-bit machine:

| | bytes | grows with |
|---|---|---|
| `nmea::receiver` | 808 | the longest sentence |
| `gpsdo::clock` | 4984, of which `discipline` 4232 | nothing |
| `gpsdo::ensemble_clock<2>`, `<4>` | 10,200 and 19,696 | the members |
| `outliers<31>`, `creep` | 536, 96 | the window; nothing |
| `steadiness<10'000>` | 161,072 | twice the longest span |
| `left_alone<14'400, 3600>` | 1,345,112 | both, together, to a power of two |
| `steadiest<2>` | 33,056; two `pps_statistics<7, 1024>` are 101,568 | the oscillators |
| `clock_filter`, `crystal` | 128, 416 | nothing |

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
- `steadiness` with holes: against the definition, summed in the test in `long double`
  over the terms that have their three readings; without holes against `adev`, bit by bit.
  Its ranges: against counts over 1000 made-up records of each kind of noise.
- `format` and `civil`: against Python's `datetime` for every day from 1972 to 2100 and
  around every leap second. `within_metres` and `good_to`: by counts on the bench.
- `clock_filter` and `crystal`: against the same recursion in decimal arithmetic of 50
  digits (Python's `decimal`), and by how often the truth was within what they claim.
- `gpsdo::clock`: against `discipline` on the same pulses, and the table of decision
  0032's amendment again with what it finds out by itself.

### In two parts

**Part one: the time itself.** Items 1 to 13, 19 and 20. It goes first, because every
other library takes its units, and because it is what the owner spoke of. In this order,
each able to land by itself: the defects; the units; `nmea::receiver`; `clocksim`;
`servo`; `gpsdo::clock`; `gpsdo::ensemble_clock`; the firmware. If it grows, the cut is
after `gpsdo::clock`.

**Part two: what readings tell.** Items 14 to 18: `robust`, `stability`, `estimation`,
`oscillator`, `hatproto`.

### Not now

| | why, and what it would take |
|---|---|
| an extended filter in `estimation`, for things that turn | no program in the tree needs one. The first that does brings its test. The plan's item stays open for it |
| time zones with their rules | a table that changes several times a year. A fixed offset is what a program can know |
| one `quality` type for these libraries and hello-web's clock | `web::wall_time` and `ntp` are the Linux lead's. The words are chosen to fit, and joining them is a proposal for him |
| the outputs of the HAT (item L6 of its plan) | unmerged work on a branch of its own |

## Consequences

A first program for a clock names four things that are on data sheets. The new objects
cost their users the memory above and a layer to read. There are two ways to each result,
and the guides show the new one first and the lower one under a heading of its own.

A loop that finds a lasting error by itself is slower to see a slow lie of a receiver that
has one: see the evidence. The guide has to say so, and `status().lasting` lets a program
warn. One receiver cannot be checked against itself; two or more remain the answer.

`servo`, `nmea`, `clocksim`, `robust` and the others get a dependency on `timebase`, for a
header of four types; `clocksim`'s bench needs `nmea` as well.

We revisit item 8's four seconds and four hours when a real receiver's record exists
(phase 15), and the names of item 11 with the first real oscillator.

## Evidence

Scratch probes on this branch, GCC 14, simulated clocks (`clocksim`), before any source.

**The lasting error.** A receiver with 2 ns of independent error, told as 2.1, and one
that lasts besides. Refusals a day, 6 runs of 5 days each:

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

| | a good receiver, today | a good receiver, finding | 1 ns that lasts 100 s, today's loop told 3 ns | the same, finding |
|---|---|---|---|---|
| drifts by 1 ns/s | 13 (15) | 13 (15) | 15 (17) | 15 (17) |
| 0.1 ns/s | 41 (45) | 43 (52) | 73 (97) | 73 (97) |
| 0.01 ns/s | 195 (233) | 230 (313) | 668 (1345), up to 6 ns off | 625 (1211), and in 2 of 21 not in five hours, up to 181 ns off |
| jumps by 2 ns | 42 (63) | 57 (204) | never | never |
| by 5 ns | 12 (20) | 14 (23) | 50 (371), and in 3 of 21 never | 44 (376), and in 2 of 21 never |
| by 20 ns | 4 (4) | 4 (4) | 4 (4) | 4 (4) |

So most of the price is the allowance's and not the search's. The two slow drifts that
were missed are the search's: it took the drift for a lasting error. The hour that item 8
looks back is against that, and was not in this probe.

**The knob.** Nine runs, learned at five settings and then told one each second, noise of
0.01 ppm. The slope over the true one: at the start both 0.97 to 1.00; after a day
`efc_model` 0.72 to 0.82, and after three days -9 to -46. The new rule keeps 0.97 to 1.00
for 30 days, and follows an ageing of 1 part in 10^9 a day to 0.25 parts in 10^9.

**The crystal.** 200 made-up crystals, a week of comparisons each ten minutes. The error
at 5 C that 19 of 20 stayed within, in seconds a day:

| comparisons good to, temperatures seen | today's defaults | `phase_noise` set | new | right within its claim, of 1200 |
|---|---|---|---|---|
| 1 ms, 9 to 25 C | 0.005 | 0.411 | 0.004 | 1133 (94%) |
| 1 ms, a cellar at 12 C | 1.54 | 0.90 | 0.09 | 1200 |
| 50 ms, 9 to 25 C | 0.25 | 1.33 | 0.20 | 1135 (95%) |
| 50 ms, a cellar | 76 | 1.03 | 0.76 | 1155 (96%) |

The thermometer of that probe was exact. As it was built, the kind's spreads are those of
the data sheets, and the thermometer jitters by 0.1 K, which the model is told. The same
count, with the test in the tree:

| comparisons good to, temperatures seen | the error at 5 C | right within its claim, of 1200 |
|---|---|---|
| 0.01 ms, 9 to 25 C | 0.002 | 1139 (95%) |
| 0.01 ms, a cellar, always 12 C | 0.81 | 1199 |
| 1 ms, 9 to 25 C | 0.005 | 1141 (95%) |
| 1 ms, a cellar, 11.7 to 12.3 C | 0.035 | 1200 |
| 1 ms, a cellar, always 12 C | 0.75 | 1199 |
| 50 ms, 9 to 25 C | 0.081 | 1186 (99%) |
| 50 ms, a cellar, always 12 C | 0.28 | 1200 |

A model that took the thermometer at its word was right within its claim 0.1% to 19% of
the time in the cellar that is always as warm.

**Two receivers, of which one drifts.** The clock's quartz is the third witness. 24 days
for each rate of drift, 576 days in all, named the wrong receiver in none. With an oven
the right one is named in 24 of 24 from 0.05 to 0.3 ns/s and from 10 ns/s on, in 13 of 24
at 1 ns/s and 3 of 24 at 3 ns/s (those runs end within a minute); at 0.03 ns/s and less
`fault()` says that it is one of the two and that it cannot tell. The truth was within
`good_to` in 98.6% or more of each row. A quartz without an oven names jumps only. Before,
two receivers named the wrong one 1 day in 24 at 0.1 ns/s and 17 in 24 at 0.01 ns/s, and
the truth was within `good_to` in 85% and 39%.

**The firmware**, `gpsdo_hat_fw` on qemu-cortex-m. "PPS was at your clock X" and the Pi's
commands took it from 71,812 to 76,308 bytes of code (+4,496), +400 of constants and +784
of data and zeroed data. The instructions of one second, counted on `gpsdo_hat_bench` with
`tools/perf/insn.py`: the measurement from 39,483 to 39,842, the whole composition on its
twin from 459,322 to 462,987, and 20,839 to count the Pi's clock. Not measured: what
`gpsdo::clock` costs a small chip each second.
