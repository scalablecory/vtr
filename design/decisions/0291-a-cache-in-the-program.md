# 0291: A cache in the program: bounded, one for each core, by SIEVE

- Status: proposed
- Date: 2026-12-29
- Phase: 12r (batch 4)
- Governs: libraries/core/cache (new)

## Context

`/cached-queries` of the benchmark suite (`benchmarks/suite/techempower.md`) wants rows
from "a cache library that people of the platform use, with a limit of its size and a way
to choose what goes", and forbids a plain map. vtr has none. A program that keeps what is
dear to make in a `std::map` today grows until its memory is gone.

This is an agent's proposal, for one of seven scenarios: it takes a published algorithm
and invents none.

## Alternatives

- **memcached** (`vtr::memcached`): a round trip for each look-up, and a second program.
  It is right for what several machines share.
- **One cache for all cores, behind a lock or in lock-free parts.** ASP.NET Core's and
  Tokio's servers have that. One copy of each row, and one `remove` for all. But every hit
  of every core touches shared memory, on a microcontroller it buys nothing, and it is
  the harder library by far. Turned down for now; a program that wants one copy can keep a
  cache in `sync::guarded`.
- **LRU.** A hit moves its entry, and one pass over many keys throws out all that is
  used often.
- **S3-FIFO**: lower misses than twelve others over 6,594 traces by its authors' own
  measurement, with two queues, a list of what went, and three numbers to set.
- **W-TinyLFU**: a sketch of frequencies beside it, more memory and more to get wrong.

## Decision

- **1. The algorithm is SIEVE** (Zhang and others, NSDI 2024): one queue, one bit for each
  entry, one hand. A hit sets the bit. When there is no room the hand goes from the oldest
  on, clears set bits and takes out the first entry without one.
- **2. The hand takes 64 steps at most** for one entry, then the next one goes whatever
  its bit says. SIEVE as published can walk through all entries at once when all were
  used, and one request would pay for that. This is ours, so the check of item 9 has it
  with and without.
- **3. It is used as `memcached::cache` is** (decision 0288), so that who knows one knows
  both:

  ```cpp
  cache::store<int, world> worlds(net, {.entries = 80'000}); // of all cores together

  auto row = worlds.get(id);
  if (!row) {
    const auto read = co_await database.one<world>("select ... where id = $1", id);
    if (read)
      worlds.fill(row, *read, 5_min);
  }
  ```

  `get` gives a copy of the value, or the right to fill. `fill` does nothing and says
  false when the key was removed since that `get`: then what was read may be the old
  value. There is no `set`.
- **4. The limit is the whole program's,** in entries or in cost
  (`{.cost = 64_MiB}`, with the cost of each value given to `fill`), and has no default.
  The cache takes `net.core().share_of` of it, as `postgres::database` does with its
  connections. Without a network it is the limit of this one object.
- **5. Every value has an end,** given to `fill`, or `cache::for_good` in words. The
  reason is item 6. One that is over is not found, and goes when its turn comes.
- **6. `remove_here(key)` removes on this core alone,** and its name says so. The copies
  of other cores live until their end. A program for which that is wrong, as with a
  sign-out, keeps the value in memcached.
- **7. One value over the whole limit** is not kept, and `fill` says false. The memory is
  the general heap's, one piece for each entry; when there is none `fill` says false, too.
- **8. Several who miss one key at once** each find out by themselves, as with
  `memcached`. To let them wait for the first is left out, for the reason in 0288.
- **9. The check before the merge:** hit rates of this code, SIEVE without the bound, LRU
  and a plain FIFO, over keys drawn by Zipf's law (0.6, 0.8, 1.0), alike, and by Zipf's
  law with a pass over all keys between; for 1 and 10 % of the keys. When the bound costs
  more than half a point anywhere, or LRU is better anywhere by more than that, this
  record says so beside its reason.

What a person writes wrongly, and what becomes of it:

| Written | What happens |
|---|---|
| a reference to the value kept across a `co_await` | there is none, `get` gives a copy; a large value is put in as a `std::shared_ptr<const T>` |
| a `std::string_view` or a span as value | does not compile: the cache would keep what is gone |
| the limit left out | does not compile |
| the limit meant for each core | an eighth of what was wanted on 8 cores: `stats()` has the entries, the limit of this core and the hits |
| no `net` given in a program on every core | the limit counts for each core: 8 times the memory. The first line of the guide says when |
| the database is written, then `remove_here` | right here; elsewhere the old value until its end. The name and the time say it, and nothing stops it |
| `fill` without a `get` | does not compile |
| `fill` forgotten | never a hit: `stats()` shows it |
| one cache for two kinds of thing with the same key type | does not compile when their values differ |
| shared by all cores as it is | does not compile: `run_on_every_core` refuses what is not guarded |

What nobody can know: a good limit. The guide says to look at `stats()` and at the memory
that there is.

## Consequences

**In the comparison.** Each core keeps its own rows, so all 10,000 on 8 cores need a limit
of 80,000, and lie there 8 times. The contract allows it: it asks for a limit, a choice,
and a statement for each row that is missing, all of which hold on each core, and says
nothing of one copy. A core has all rows only after it was asked for them, so the first
seconds ask PostgreSQL up to 8 times as often; the warm-up covers that, and the counters
show when it is over. The page of the comparison says that vtr has a cache for each core
and the others one for all threads, with the memory of each server measured.

A limit of 10,000 for all cores would be the others' number and not their cache: each core
would then keep 1,250 rows, and seven of eight look-ups would go to the database.

## Evidence

- SIEVE: [the paper's
  page](https://www.usenix.org/conference/nsdi24/presentation/zhang-yazhuo), read
  2026-12-29: on more than 45 % of 1,559 traces fewer misses than nine other algorithms,
  the next best on 15 %; made for web caches. The authors' page names no case in which it
  is bad; item 9 looks for one, the pass over all keys.
- S3-FIFO: [its authors' page](https://s3fifo.com/), read 2026-12-29.
- Not measured yet: item 9, and the bytes of an entry.
