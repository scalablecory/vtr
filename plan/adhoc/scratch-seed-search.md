# A test that finds its seed: design (12m `simulation`, decision 0275)

A proposal; no library code yet. A prototype in a scratch directory compiled and ran every
program below, on the tree's headers with changed copies of `world.hpp`, `devices.hpp`,
`devices.cpp` and `panic.hpp`. Numbers: g++-14 `-O2`, 32 threads, other workers building
(load 4 to 7). What the prototype does not have is marked "not tried".

## The first example

The shop and the customer stay the guide's `pizza.hpp`, without `tell`: 72 lines that know
no simulation. This is the rest, whole:

```cpp
#include "pizza.hpp"
#include <vtr/sim/search.hpp>

// One evening, on a radio as bad as its seed says.
void evening(sim::test_bench& bench, bool careful) {
  bench.network().config() = bench.any_weather();
  auto shop = bench.socket("shop"), customer = bench.socket("customer");
  paged_buffer_pool<> papers(100); // each holds a message of up to 100 bytes
  kitchen oven{.careful = careful};
  bool thanked = false;

  bench.start("shop", run_shop(bench.loop, shop, papers, oven, bench.closing()));
  bench.run(order_pizza(bench.loop, customer, papers, shop.local_endpoint(), thanked));
  bench.finish();

  bench.must(oven.pizzas <= 1, "never two pizzas for one order");
  bench.must(oven.pizzas == 1 || !thanked, "no thanks without a pizza");
}

int main() { return sim::search(1000, evening, /*careful=*/false) ? 0 : 1; }
```

It prints, after 6 ms:

```text
seed 6 breaks the rule "never two pizzas for one order"
    0.000 s  customer -> shop  "pizza, order 17"  arrives at 0.956 s
    0.956 s  shop -> customer  "pizza, order 17"  arrives at 1.588 s
    1.000 s  customer -> shop  "pizza, order 17"  arrives at 1.347 s
    1.347 s  shop -> customer  "pizza, order 17"  arrives at 2.334 s
20 of 87 broke it; this one has the fewest faults. Again: VTR_SEED=6
```

Nothing was lost: a slow answer is enough, which the guide's own search did not show. In
the guide's weather (1 of 100 lost) it finds the guide's evening 45, with `LOST` on its
second line, and the guide's 16 of 1000.

**Again, and in a debugger.** `VTR_SEED=6 ./pizza` runs that seed alone, on the main
thread, nothing recompiled, and aborts where the rule breaks: `VTR_SEED=6 gdb ./pizza`
stops with `evening()` and its line in the backtrace (tried). In a program with several
searches each one runs that seed; the test's filter picks one.

## The parts

- `sim::trial`: a run's seed, rules and story. For a test that has a world of its own
  (`sim_network`, an office, a twin): `trial.watch(net.w)`.
- `sim::test_bench`, a `trial` with `world`, `clock`, `devices` and `loop`, public as
  today, and a network with named sockets. `run(task, sources...)` polls what else moves
  (a USB host, a card slot). Without a search, `sim::test_bench bench(7);` is a fixture's
  base.
- `sim::search(seeds, evening, args...)`: `evening` takes either. It prints, and returns
  what it found.

**Rules.** `must(holds, words)` at a moment; `always(check, words)` after each turn of the
loop. Four rules hold unasked:

| Broken when | What it says |
|---|---|
| all wait, and nothing can happen | `it ends: it waits, and nothing can happen any more`, with who waits for what |
| a million turns and the clock stands | `it ends: it goes round, and the clock does not move` |
| the world's time passes `bench.limit` (a day) | `it ends: it has not within its limit` |
| an assertion or an exception | its text and line: a lost lease, a timer left armed |

So "nothing leaked" is what pools and the executor assert already, now with a seed. A
leaked coroutine frame stays AddressSanitizer's to find. A loop that never gives the
executor a turn is not seen from inside: after 60 s of real time the search names the seed
and ends the program, its one answer that depends on the machine (not tried).

**A broken run is left standing.** Its tasks wait with references into its frame, so it
can be neither unwound nor destroyed (`network-testing` ends the program for that reason).
Each run is on a thread of the search's; one that breaks parks there for good, and another
thread goes on. So one mechanism serves a hang, a panic and a rule broken in the middle.
The search ends at the 20th bad seed: at most 20 stay, and as many as there are threads.
For panics, `core`'s `panic_hook`, today Windows' alone, comes to every hosted build: one
load on the way to `abort`.

**The simplest story, not a smaller one.** I refuse the search for gentler weather: one
message that is no longer lost shifts every later draw, so the smaller story is another
run, perhaps of another bug. Instead the search goes on to 20 bad seeds and tells the one
with the fewest faults, then the fewest messages: a real run, in the weather asked for.
Other broken rules are counted on lines of their own; two bugs that break one rule still
look like one. The story is told from a second run. If that one differs, the search says
that something outlives a run (a static, the real clock) and tells none.

**Threads.** One by default, since a rule may add to a variable of its test's, as many of
ours do; `search_with({.threads = 8}, ...)` for more. Seeds are handed out in order, and
what lies beyond the 20th bad one is not counted, so the answer is the same: ten programs,
good and bad, printed the same text with 1, 3 and 16 threads, five times each, and seven
of them also with 1 and 8 under AddressSanitizer, ThreadSanitizer and Clang.

| | Today | Then, 1 thread | 8 threads |
|---|---|---|---|
| 1,000 evenings, mild / foul | 2.6 / 3.6 ms | 3.4 / 4.7 ms | |
| 200,000 evenings (careful, any weather) | | 0.7 to 0.9 s | 0.25 s |
| `netstack`'s 20 uploads of 2 MiB | | 82 to 106 ms | 19 ms |

**What a search that finds nothing says.**

```text
1000 runs, no rule broken. 3 of them differ.
2047 messages: 31 lost, 0 came twice, 0 overtook another, 0 damaged
```

That is the careful shop in the guide's mild weather, and the reason for the middle
number: a thousand good evenings were three. With `any_weather()` all 1000 differ. It
draws latency (1 to 200 ms), jitter (to 2 s), loss (to 40%) and doubles (to 30%) from the
seed, each of the last three absent in half of the evenings. What `at` and `when` had
planned is counted too: "in 670 of them: the adapter is pulled out" (in 330 the program
had ended before).

## Three of ours, before and after

**net: `netstack_test`'s bulk transfer.** Before (the coroutines stay as they are):

```cpp
  int stalled = 0;
  for (std::uint64_t seed = 1; seed <= 20; ++seed) {
    sim::link_config link; // and five lines that set it
    stream_fixture f(seed, link, 128 * 1024, 128 * 1024);
    constexpr std::size_t total = 2u << 20;
    std::size_t sent = 0, got = 0;
    const bool done = f.n.run(bulk(f, total, &sent, &got), seconds(900));
    if (!done || got != total) {
      ++stalled;
      std::fprintf(stderr, "  seed %llu: sent %zu, received %zu of %zu\n",
                   static_cast<unsigned long long>(seed), sent, got, total);
    }
  }
  CHECK_EQ(stalled, 0);
```

An upload that is not done leaves its tasks waiting in a fixture that is then destroyed.
After:

```cpp
void upload(sim::trial& trial) {
  stream_fixture f(trial.seed(), bad_line, 128 * 1024, 128 * 1024);
  trial.watch(f.n.w);
  constexpr std::size_t total = 2u << 20;
  std::size_t sent = 0, got = 0;
  trial.must(f.n.run(bulk(f, total, &sent, &got), seconds(900)), "the upload ends in time");
  trial.must(got == total, "all of it arrives");
}
// in the TEST_CASE:
  CHECK(sim::search(20, upload));
```

With a limit of 3 s in place of 900 it says in its first line what was slow: the first
frame was `LOST`, and the next one left a second later. The rest is
`card 01 -> card 02 1514 bytes`, 897 lines of which it prints 24. A frame needs words
(`SYN`, `ACK 4200`), so a trial takes a function that explains bytes, and `sim_network`
brings one for TCP (not tried).

**storage: `sd`'s card that is taken out within a write.** Before, the fixture has a loop
of its own (`run`, 24 lines) with a hook `each_pass`, and the test picks the third block:

```cpp
  f.each_pass = [&] {
    if (!out && f.sc.blocks_written == before + 3) {
      out = true;
      f.sc.power_cycle();
    }
  };
```

After, any block of ten saves (`save_ten` saves again what failed, 20 lines):

```cpp
void taken_out(sim::test_bench& bench) {
  sd::testing::sim_card in_slot;
  sd::testing::sim_host slot(in_slot);
  sd_card card(slot, bench.loop);
  int saved = 0;
  bench.when([&, at = bench.dice().below(80)] { return in_slot.blocks_written >= at; },
             "the card is taken out and put back", [&] { in_slot.power_cycle(); });
  bench.run(save_ten(bench.loop, card, saved), slot);

  for (int i = 0; i < 80; ++i)
    bench.must(in_slot.block(static_cast<std::uint64_t>(i))[511] == std::byte(i / 8 + 1),
               "what was saved is on the card");
}
```

`1000 runs, no rule broken. 80 of them differ.` A `save_ten` that takes a failed save for
a good one breaks the rule in 20 of 21. This one showed what a bench made for the pizza
would hide: the card answers in no time, so there is no moment to pick on the clock. Hence
`when`.

**usb: the bench of `usb_test`.** Its `sim_bench.hpp` makes world, clock and executor and
has a run loop of 22 lines. After:

```cpp
struct bench : sim::test_bench {
  explicit bench(ecm_model::options o = {}, unsigned channels = 4) : hc(channels), fn(o) {
    hc.attach(&fn);
  }
  ~bench() { hc.shutdown(); }
  sim_host hc;
  ecm_model fn;
  fixed_buffer_pool<2048, 32> pool;
  bool run(task<void> t, time::duration limit = time::seconds(60)) {
    return try_run(std::move(t), limit, hc) == end::done;
  }
};
```

With it (and two references for the old names `w` and `ex`) the 110 cases of `usb_test`,
`recovery_test` and `usb_hub_watch_test` pass unchanged. `try_run` is for a test that
expects no end. A search that pulls the adapter out while it sends holds in 1000 runs; I
have not seen its rules fail, so a mutant has to show that they can.

140 files make a `virtual_clock` by hand, and 73 in tests, examples and testing headers
have the loop with the `done` hook. This batch converts these three; the others when they
are next touched.

## Faults

- **Loss, delay, doubles, damage:** the configuration, live. `ethernet_segment` has
  `config()`; `datagram_network` gets it.
- **A cable:** `bench.at(bench.between(a, b), "the cable is pulled out", ...)` sets the
  loss to 1. What is on its way still arrives, as in life. `bench.dice()` and `between`
  are the trial's own, so asking them changes no draw of the world. Streams have
  `sim::cable`.
- **No memory from now on:** `sim::buffers`, a `paged_buffer_pool` whose `try_acquire`
  lends nothing while it is out. In the wish's own case `fail_after` refused 0 times in 30
  s, and this 56 times. Code that takes a `buffer_pool&` goes past that function: for it
  the pool takes its free buffers into its own hand after each turn (not tried).
- **The clock that moves at each reading:** `bench.clock.move_at_each_reading(...)`, as
  is.
- **A drive that loses power:** `at_every_cut` stays what it is. It tries every write and
  needs no luck, no clock and no network; a search by seed would be weaker. A program with
  a disk and a network cuts its `simulated_disk` in a `when`.

I refuse one wish: `receive_from` with an empty lease is `async-io`'s.

**A fuzz input as a seed:** no. The seed goes through a mixer, so inputs that differ by a
bit give unrelated runs and coverage guides nothing; the search is then the same and
faster. What would work is the input as the dice, each byte a draw. That changes
`sim::rng`, which every test's trace depends on. It gets a line in the plan, not this
batch.

## The same seed, the same run

Three additions to existing files: `world::watch` with a `passage` for each message,
`datagram_network::config()`, and in `devices.cpp` 25 lines that report what was already
drawn. No draw, event or trace record is added or moved. Shown so far: 2,000 seeds over
UDP and 300 of TCP over Ethernet, with every fault that each has, give the same trace
hash, count and end time with the tree's code, the changed code, and the changed code with
a watcher (2,300 different hashes). In the batch: a scratch copy of `world` writes down
its hash at its end, and every test that uses `vtr/sim/` runs with it before and after.
And a new test keeps twelve hashes (each device, two seeds, calm and foul), so that the
next change to a draw fails by name.

**Needs the Linux lead's yes:** of the 25 lines, those in the datagram's `submit`, and
`config()`. They change nothing it does, but the file is theirs. Without it, I wrap the
socket, and a story can say "never arrived" but not "lost".

## What I am least sure of

1. **Parked threads.** It is unusual, and cheap only because of the 20. Not tried on
   Windows.
2. **`CHECK` and `REQUIRE` within an evening.** The harness counts in plain variables and
   `REQUIRE` jumps to the main thread's stack: from a search's thread that is undefined. I
   would have the harness (a tool, not a library) hand a failed check to the trial of its
   thread, so that a `CHECK` is a rule. Until then an evening may use `must` alone, and
   nothing but the guide says so.
3. **"Fewest faults" as "simplest".** Right in the pizza's three weathers. For TCP, where
   a run has some 2,000 faults (most of them overtakings), it picks almost at random.
4. **`finish()` can be forgotten.** Then the pool asserts first, and the text names a pool
   and not the shop. I would add who still runs to each panic's text; no better idea yet.
5. **An environment variable** in a library for tests. The alternative is `sim::again(6,
   evening)`, which needs an edit and a build.
