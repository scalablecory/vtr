# random

Status: preview (0.4.0). Decision 0021.

Names: target `vtr::random`, include `<vtr/random/...>`, namespace `vtr::random`.

Entropy sources, keyed hashing and a fast generator for protocol randomness: ISN secrets,
transaction IDs, randomized delays and port offsets. It is not a vetted generator of
long-term keys. Header-only, freestanding, no allocation, no global state.
[USAGE.md](USAGE.md) shows it in use.

- the `entropy_source` abstraction, with one contract suite for its implementations;
- SipHash-2-4, and keys that cannot be default-constructed;
- a seeded generator with fast key erasure and unbiased bounded draws;
- the retry and health-check policy for a CPU's random-number instructions;
- a predictable source refused, when a program compiles, where keys are made.

Implementations of the entropy abstraction: `platform::cpu_entropy` (x86-64 bare metal),
`random::getrandom_source` (`random-linux`), `random::bcrypt_source` (`random-windows`),
`random::seeded_source` / `sim::entropy`. A program for Linux and Windows names neither:
`random::system_source` in `vtr/random/system.hpp` is the one of its system, from the
CMake component `random-system`.

API: `vtr/random/generator.hpp` (`generator`, `seed_from`), `vtr/random/entropy.hpp`
(`entropy_source`, `make_key`, `seeded_source`), `vtr/random/siphash.hpp` (`key`,
`derive`, the hashes), `vtr/random/predictable.hpp` (`refuse_predictable`,
`predictable_on_purpose`), `vtr/random/hardware.hpp`.

Examples: `examples/random_example.cpp` (six throws of a die), `examples/random_cards.cpp`
(a fair shuffle, two independent generators), `examples/random_cloakroom.cpp` (a code only
the key's owner can check), `examples/random_no_chance.cpp` (a source that fails, a
generator repeated by `copy()`) and `examples/random_cards_test.cpp` (a repeatable test).

Untrusted input: none.
Footprint gate: `random_footprint`.

## Files

- `include/vtr/random/entropy.hpp`: the `entropy_source` concept (`bool
  fill(std::span<std::byte>)`), `entropy_ref`, `make_key()`, and `seeded_source`
  (deterministic; the simulator's source).
- `include/vtr/random/siphash.hpp`: SipHash-2-4 (`siphash24`, `siphash24_words`),
  SipHash-1-3 for keying hash tables (`siphash13`, `siphash13_words`), `random::key` (no
  default constructor, so config fields of that type cannot be forgotten) and `derive()`
  for domain-separated subkeys.
- `include/vtr/random/generator.hpp`: `random::generator`, SipHash-2-4 in counter mode
  with fast key erasure every 2^16 outputs; `below()` and `between()` are unbiased,
  the latter for every range of `int64_t` and in the type of its ends; `fill()`, `fork()`,
  `copy()`; a uniform random bit generator for the standard's algorithms and
  distributions; `generator::from(entropy)`, which throws rather than make one without a
  secret, and `seed_from(entropy, generator)` for one that is there already.
- `include/vtr/random/hardware.hpp`: `hardware_source<Hw>`, the retry and health-check
  policy for a CPU RNG instruction pair (the platform plugs in RDSEED/RDRAND).
- `include/vtr/random/predictable.hpp`: `predictable_source` (one that says so, as
  `seeded_source` does), `refuse_predictable()`, which does not compile for one, and
  `predictable_on_purpose` for tests.
- `include/vtr/random/testing/entropy_contract.hpp`: the shared contract suite.
- `examples/cards.hpp`: the pack and the shuffle of two of the examples.

## Ownership, cancellation, allocation
Value types; nothing is shared or allocated. A generator is not thread-safe (single core).

### Errors

`make_key(source)` and `generator::from(source)` throw `io_failure` (`io_failure`) when
the source has nothing to give: there is then no key and no generator. A source's `fill`,
`make_key(source, out)` and `seed_from` return `false` then, and the key or the generator
is unchanged. A source of your own does not throw: the last two are `noexcept`, and so is
`entropy_ref`. Nothing else throws, and a program that calls only these links no throw.

## Limits and frames
Hardware entropy, per 64-bit word: up to 128 RDSEED attempts, then up to 10 RDRAND
attempts, and at most 4 repeated words discarded, before it reports failure. No
coroutines, no frames, no allocation.

## Known hazards

- **A key has one use.** `generator(k)` gives `siphash24_words(k, {0})`, `{1}` and so on,
  and `derive(k, 7)` is the pair for `{7, 0}` and `{7, 1}`. One key for a generator and
  for codes that others see gives the generator's future away. `derive` a key for each
  use, and use the original for nothing else.
- **A predictable source is not always noticed.** `refuse_predictable` sees only the type:
  a source of your own that does not say `predictable`, or one behind an `entropy_ref`,
  passes.
- **A process that forks has two copies.** After `fork(2)` parent and child draw the same
  numbers: make a new key in the child.
- **A range that is upside down is not refused.** `between(6, 1)` gives 6 and
  `below(0)` 0.
- **A generator that was moved from repeats the other's numbers.** It does not copy
  without `copy()`, but a move leaves the old one as it was: do not draw from it again.
- **What the standard makes of a generator differs.** `std::ranges::shuffle` and the
  distributions give other results for one key on Linux and on Windows; `below` and
  `between` give the same everywhere.

## Not supported
A vetted DRBG for long-term keys (phase 10 crypto); entropy estimation; reseeding a
generator from the source during operation (compositions key once at start-up).

## Verification
`tests/random_test.cpp`: SipHash-2-4 and SipHash-1-3 reference vectors, generator
uniformity and rekeying, `between` over ranges up to all of `int64_t` and in other types,
copies that only `copy()` makes, a shuffle, `make_key`'s throw and `from`'s,
hardware-source fallback, retries and health failures (scripted fake), the contract on the
seeded source and rejection of a stuck source. The contract also runs against getrandom
(`random_linux_test`), Windows (`random_windows_test`), the simulator
(`simulation_contracts_test`) and RDRAND under KVM (`entropy_contract_qemu`). The
examples' output is compared line for line. `random_dropped_*`: a dropped `fill` draws a
warning. `random_predictable_*`: `refuse_predictable` stops a seeded source with its
sentence, and lets the others compile. Mutations: `tests/mutations.json`.

## Benchmarks

2026-12-07, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads, not pinned), clang 20
optimized (linux-clang), fastest of 5 runs at a 1-minute load average of 4.2 to 6.6 (the
machine is shared). Reproduce with `tools/bench/collect.py random_bench`.

| Benchmark | ns/op |
|---|---|
| siphash24 of a 12-byte four-tuple (ISN, port key) | 27.8 |
| generator next() | 22.8 |
| generator below(2001) | 22.8 |

Used per connection setup and per DHCP/mDNS event, not per packet.

2026-12-24, AMD Ryzen 9 5950X, `-O2`, best of 7 runs of 5 million in a scratch program,
at a 1-minute load average of 6 to 8 (the machine is shared). The standard's die is its
uniform distribution of integers, 1 to 6, over the 64-bit Mersenne Twister:

| ns/op | GCC 14 | Clang 20 |
|---|---|---|
| `between(1, 6)` | 8.7 | 10.1 |
| the standard's die | 2.7 | 2.0 |
| `siphash24_words` of one word | 7.7 | 9.0 |
| `siphash13_words` of one word | 4.5 | 5.6 |
