# random

Status: preview (0.4.0).

Entropy sources, keyed hashing and a fast generator for protocol randomness (decision
0021): ISN secrets, transaction IDs, randomized delays and port offsets. Header-only,
freestanding, no allocation, no global state.

- the `entropy_source` abstraction, with one contract suite for its implementations;
- SipHash-2-4, and keys that cannot be default-constructed;
- a seeded generator with fast key erasure and unbiased bounded draws;
- the retry and health-check policy for a CPU's random-number instructions.

Implementations of the entropy abstraction: `platform::cpu_entropy` (x86-64 bare metal),
`random::getrandom_source` (`random-linux`), `random::bcrypt_source` (`random-windows`),
`random::seeded_source` / `sim::entropy`.

Example: `examples/keys.cpp`.

Untrusted input: none
Footprint gate: `random_footprint`

## Files

- `include/vtr/random/entropy.hpp`: the `entropy_source` concept (`bool
  fill(std::span<std::byte>)`), `entropy_ref`, `make_key()`, and `seeded_source`
  (deterministic; the simulator's source).
- `include/vtr/random/siphash.hpp`: SipHash-2-4 (`siphash24`, `siphash24_words`),
  SipHash-1-3 for keying hash tables (`siphash13`, `siphash13_words`), `random::key` (no
  default constructor, so config fields of that type cannot be forgotten) and `derive()`
  for domain-separated subkeys.
- `include/vtr/random/generator.hpp`: `random::generator`, SipHash-2-4 in counter mode
  with fast key erasure every 2^16 outputs; `below()` is unbiased (Lemire), `between()`,
  `fill()`, `fork()`; `seed_from(entropy, generator)`.
- `include/vtr/random/hardware.hpp`: `hardware_source<Hw>`, the retry and health-check
  policy for a CPU RNG instruction pair (the platform plugs in RDSEED/RDRAND).
- `include/vtr/random/testing/entropy_contract.hpp`: the shared contract suite.

## Ownership, cancellation, allocation
Value types; nothing is shared or allocated. A generator is not thread-safe (single core).

## Limits and frames
Hardware entropy, per 64-bit word: up to 128 RDSEED attempts, then up to 10 RDRAND
attempts, and at most 4 repeated words discarded, before it reports failure. No
coroutines, no frames, no allocation.

## Known hazards
- **Generators are values.** Copying one gives a second generator with the same future
  output: two users of copies draw the same transaction IDs or delays. Pass generators
  by reference; copy one only to replay it (tests).

## Not supported
A vetted DRBG for long-term keys (phase 10 crypto); entropy estimation; reseeding a
generator from the source during operation (compositions key once at start-up).

## Verification
`tests/random_test.cpp`: SipHash-2-4 and SipHash-1-3 reference vectors, generator
uniformity and rekeying, hardware-source fallback, retries and health failures (scripted
fake), the contract on the seeded source and rejection of a stuck source. The contract
also runs against getrandom (`random_linux_test`), Windows (`random_windows_test`), the
simulator (`simulation_contracts_test`) and RDRAND under KVM (`entropy_contract_qemu`).
Mutations: `tests/mutations.json`.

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
