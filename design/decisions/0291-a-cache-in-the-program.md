# 0291: A cache in the program: bounded, one for all cores, by SIEVE

- Status: proposed
- Date: 2026-12-29
- Phase: 12r (batch 4)
- Governs: libraries/core/cache (new), `benchmarks/suite/servers/vtr/`,
  `benchmarks/suite/techempower.md`

## Context

`/cached-queries` of the benchmark suite (`benchmarks/suite/techempower.md`) wants rows
from "a cache library that people of the platform use, with a limit of its size and a way
to choose what goes", and forbids a plain map. vtr has none. A program that keeps what is
dear to make in a `std::map` today grows until its memory is gone.

The owner, 2026-12-29, about the servers on every core: "I want to make sure these are
still just a single TCP/QUIC port and not like running 4 completely isolated servers".
The lead's reading: a visitor must not get another answer because of the core that they
reached.

The rest is an agent's proposal, for one of seven scenarios: it takes a published
algorithm and invents none.

## Alternatives

- **memcached** (`vtr::memcached`): a round trip for each look-up, and a second program.
  It is right for what several machines share.
- **A cache for each core.** The first proposal, and the fastest. After a price has
  changed, one core removes it and the others show the old one; a row lies there as often
  as there are cores. Not the plain way, for the owner's words above.
- **One `sync::guarded` around all of it.** The least code. On four and more cores a
  request with many look-ups waits for the others (the table below).
- **Hits that read without a lock,** by a version for each group of entries. Faster
  than 64 parts in every row of the table (a hundred look-ups on 8 cores: 3.6 and 4.0 us
  at the median, not 5.4 and 5.8), but slower at the median when the cores do nothing but
  look up (6.0 and 7.1 us, not 5.1 and 6.8). It is right only for values that are copied
  as plain bytes, so it would be a second implementation beside one for texts. Turned down
  for that, not for its speed.
- **LRU.** A hit moves its entry, and in every draw below it finds less.
- **S3-FIFO**: lower misses than twelve others over 6,594 traces by its authors' own
  measurement, with two queues, a list of what went, and three numbers to set.

## Decision

- **1. One object for all cores,** `cache::shared<Key, Value>`, of a type that is made for
  threads. It is given to `net::run_on_every_core` like any other that the cores share.
  What one core fills in, all find; what one removes is gone for all when the call
  returns.
- **2. It is used as `memcached::cache` is** (decision 0288), so that who knows one knows
  both:

  ```cpp
  cache::shared<int, world> worlds({.entries = 10'000});
  net::run_on_every_core(serve, worlds, ...);

  auto row = worlds.get(id);
  if (!row) {
    const auto read = co_await database.one<world>("select ... where id = $1", id);
    if (read)
      worlds.fill(row, *read);
  }
  ```

  `get` gives a copy of the value, or the right to fill. There is no `set`.
- **3. A `fill` that comes too late does nothing** and says false: when the key was
  removed on any core since that `get`, what was read may be the old value. What is
  compared is a count of removals for each part (item 4), so a removal of another key
  there can refuse a `fill`, too. That costs one more question to the database, and never
  a wrong answer.
- **4. It has parts,** by the key's hash, each a `sync::guarded` with a queue of its own.
  Their number is one constant inside, which no call shows. It is 1, 16 or 64: the
  component's benchmark decides on a quiet machine, with the count that the parts share.
  No hit reads without a lock. The limit is common to all: `.entries = 10'000` is
  10,000, wherever the keys fall. A count that all parts share is changed when an entry
  comes or goes, and not by a hit. When all are taken, the part that wants one gives up
  one of its own, or when it has none, the next part that has.

  **A requirement** (2026-12-31, from decision 0292's runs on 8 processors): a look-up of
  rows that are there may not hold every core up. Held against it:
  - 16 or 64 parts meet it. A hit holds one part for one look-up, and the cores that ask
    the others go on.
  - **One part does not,** so 1 is no choice for a `cache::shared` on several cores, also
    when a quiet machine shows no difference. A core that stops inside the guard holds all
    others up, and in an image they compute nothing meanwhile and count as busy. The
    choice is between 16 and 64.
  - Parts alone are not enough for a request of many look-ups. Each takes a guard whose
    memory another core had last: 35 of them move up to 35 guards, where one guard moves
    once ("Evidence": a hundred look-ups cost more at the median with parts). So a hit
    writes nothing but the guard: it sets SIEVE's bit only when that is clear. The
    benchmark has a request of 35 and of 100 look-ups as well as one, on 4 and 8 cores.
- **5. What goes is chosen by SIEVE as published** (Zhang and others, NSDI 2024), in each
  part: a hit sets a bit, and a hand goes from the oldest on, clears set bits and takes
  out the first entry without one.
- **6. The limit is in entries,** and has no default.
- **7. One core pays for no lock:** `cache::store<Key, Value>` is one such part with the
  same calls and no guard, for a program on one core. It is not for several, and
  `run_on_every_core` refuses it. Given as `net::one_each<cache::store<...>>` it is the
  cache for each core, for who has measured that they need it; that is the same class and
  no other interface, and its page says what a `remove` does not reach then.
- **8. No memory:** `fill` says false. Several who miss one key at once each find out by
  themselves, for the reason in 0288.
- **9. One time for the whole cache,** given where it is made: `.at_most_for = 5_min`. An
  entry that is older is a miss when it is asked for, and may be filled again. There is no
  timer, and no end for each value. A cache made without it keeps no time in its entries
  and reads no clock. What another program changes in the database is then found as it was
  until its entry goes, and the guide says that where it shows how a cache is made.

What a person writes wrongly, and what becomes of it:

| Written | What happens |
|---|---|
| a reference to the value kept across a `co_await` | there is none, `get` gives a copy; a large value is put in as a `std::shared_ptr<const T>` |
| a `std::string_view` or a span as value | does not compile: the cache would keep what is gone |
| the limit left out, or 0 | does not compile; is refused when it is made |
| `cache::store` given to all cores | does not compile; the message names `cache::shared` |
| removed first, then the database written | another request can fill in the old value between the two. The guide writes first and removes then |
| the price changed by another program | the old one for `.at_most_for`; without it, until its entry goes: item 9, and the first hazard of the README |
| `fill` without a `get` | does not compile |
| `fill` forgotten | never a hit: `stats()` shows it |
| the caches of two kinds of thing swapped | does not compile when their values differ |

What nobody can know: a good limit. The guide says to look at `stats()` and at the memory
that there is.

## Consequences

**In the comparison** all three servers have one cache for all threads, with the same
limit of 10,000, and each row lies there once.

**The longest walk** was 843 to 1,223 steps of 10,000 in the draws below, and all 9,999
when a pass over all keys came between; with 1,000 entries it was 887 to 999. When every
entry was used since the hand last came by, the next one that comes walks past all of its
part. Without parts that was 20 us for 10,000 entries, 0.2 ms for 100,000 and 3 ms for a
million, once, after which the bits are clear. One of 64 parts has a 64th of them: by
these numbers some 0.05 ms for a million, under that part's guard alone. To be measured
with the library.

## Evidence

By a probe that is not the library, with Clang 20 at -O2 on a Ryzen 9 5950X, each thread
on a processor of its own among other programs (load 12 to 14). Shapes, not speeds: two
runs, both given.

**What the look-ups of one request cost,** nine hits in ten, 10 us of other work between
two requests; median / P99 in ns.

| Look-ups, cores | A cache for each core | One guard | 16 parts | 64 parts | Hits without a lock |
|---|---|---|---|---|---|
| 1, on 1 | 160 / 620, 140 / 670 | 160 / 660, 180 / 970 | 240 / 800, 190 / 610 | 250 / 830, 130 / 460 | 100 / 420, 90 / 330 |
| 1, on 4 | 110 / 470, 110 / 450 | 100 / 520, 90 / 470 | 100 / 350, 100 / 380 | 120 / 440, 100 / 400 | 60 / 270, 60 / 180 |
| 1, on 8 | 60 / 400, 60 / 200 | 140 / 1,230, 90 / 580 | 120 / 650, 100 / 380 | 110 / 500, 100 / 430 | 60 / 190, 60 / 290 |
| 100, on 1 | 1,390 / 4,890, 1,320 / 2,350 | 2,080 / 4,770, 2,020 / 3,230 | 3,200 / 14,490, 2,950 / 14,480 | 3,360 / 16,130, 2,990 / 5,430 | 1,740 / 4,140, 1,760 / 2,450 |
| 100, on 4 | 1,410 / 3,190, 1,320 / 2,600 | 3,210 / 38,599, 3,580 / 37,390 | 4,790 / 20,570, 5,750 / 15,150 | 4,510 / 15,900, 4,680 / 14,550 | 2,250 / 6,900, 2,540 / 6,470 |
| 100, on 8 | 1,400 / 3,000, 1,320 / 2,540 | 3,880 / 2,134,202, 3,540 / 1,588,127 | 7,020 / 653,955, 8,270 / 50,690 | 5,410 / 271,357, 5,810 / 23,250 | 3,550 / 15,170, 4,000 / 12,919 |

One look-up costs a tenth of a microsecond either way, and one guard would do. With a
hundred for each request, as `/cached-queries` has, one guard has the better median and a
P99 of about 2 ms on 8 cores. The likely cause, not looked at, is a thread that loses its
processor to another program while it is in the guard, and holds up all others. With 64
parts P99 was 0.27 ms in one run and 0.02 in the other. The median of 5.4 and 5.8 us
instead of 1.4 and 1.3 is what one copy for all costs a request of a hundred look-ups,
some 0.04 us each. On a quiet machine the difference between one guard and 64 parts may
vanish; their number is not 1 even then (item 4, the requirement). The count that the
parts share (item 4) was not in the probe.

**What one guard costs `/cached-queries` as it is** (the shop's `recent_rows`, one guard
and LRU, 35 look-ups a request, all rows there; Clang 20 at -O2 on the same Ryzen, the
guard as an image has it; 2026-12-31, on a quiet computer, load 1 to 4, means of five
rounds of a second). Microseconds for the look-ups of one request, mean / median:

| Cores, requests a second | One set for all | A set for each core |
|---|---|---|
| 4, 191,000 | 0.40 / 0.37 | 0.25 / 0.24 |
| 8, 291,000 | 0.47 / 0.39 | 0.29 / 0.25 |
| 4, 191,000, other processors | 0.38 / 0.36 | 0.25 / 0.24 |
| 8, 291,000, other processors | 0.43 / 0.39 | 0.26 / 0.25 |

The rates are those of h2c at 75 % on Hyper-V (decision 0292). "Other processors" is every
second core of the computer and not neighbours. So one guard costs such a request some 0.2
us at these rates. Beside other programs (load 8 to 11) the mean on 8 cores was 1.7 and
2.3 us with one set, and 0.4 with one for each core. The likely reason, not looked at, is
a core that is held up inside the guard. At full speed, with nothing but look-ups, 8 cores
together did fewer than 1 alone.

**Hit rates,** 2,500,000 draws of 100,000 keys by Zipf's law, behind 500,000 to fill:

| Skew, entries | SIEVE | LRU | SIEVE, with passes | LRU, with passes |
|---|---|---|---|---|
| 1.0, 1,000 | 60.6 % | 50.6 % | 60.2 % | 50.6 % |
| 1.0, 10,000 | 78.7 % | 73.7 % | 78.7 % | 73.3 % |
| 0.8, 1,000 | 31.9 % | 20.5 % | 32.0 % | 20.5 % |
| 0.8, 10,000 | 54.9 % | 46.9 % | 55.6 % | 46.6 % |

"With passes" has one over all keys after every 500,000 draws. In no row is LRU better.
This is one queue; the library's 64 are drawn again when they are there.

Published: SIEVE, [the paper's
page](https://www.usenix.org/conference/nsdi24/presentation/zhang-yazhuo): on more than
45 % of 1,559 traces fewer misses than nine other algorithms, the next best on 15 %, made
for web caches. S3-FIFO, [its authors' page](https://s3fifo.com/). Both read 2026-12-29.
