# random

Status: experimental (0.1.0).

Entropy sources, keyed hashing and a fast generator for protocol randomness (decision
0021). Header-only, freestanding, no allocation, no global state.

- `vtr/random/entropy.hpp`: the `entropy_source` concept (`bool fill(std::span<std::byte>)`),
  `entropy_ref`, `make_key()`, and `seeded_source` (deterministic; the simulator's source).
- `vtr/random/siphash.hpp`: SipHash-2-4 (`siphash24`, `siphash24_words`), `random::key`
  (no default constructor, so config fields of that type cannot be forgotten) and
  `derive()` for domain-separated subkeys.
- `vtr/random/generator.hpp`: `random::generator`, SipHash-2-4 in counter mode with fast
  key erasure every 2^16 outputs; `below()` is unbiased (Lemire), `between()`, `fill()`,
  `fork()`; `seed_from(entropy, generator)`.
- `vtr/random/hardware.hpp`: `hardware_source<Hw>`, the retry and health-check policy for
  a CPU RNG instruction pair (the platform plugs in RDSEED/RDRAND).
- `vtr/random/testing/entropy_contract.hpp`: the shared contract suite.

Implementations of the entropy abstraction: `platform::cpu_entropy` (x86-64 bare metal),
`random::getrandom_source` (`random-linux`), `random::seeded_source` / `sim::entropy`.

## Ownership, cancellation, allocation
Value types; nothing is shared or allocated. A generator is not thread-safe (single core).

## Not supported
A vetted DRBG for long-term keys (phase 10 crypto); entropy estimation; reseeding a
generator from the source during operation (compositions key once at start-up).

## Verification
`tests/random_test.cpp`: SipHash reference vectors, generator uniformity and rekeying,
hardware-source fallback, retries and health failures (scripted fake), the contract on
the seeded source and rejection of a stuck source. The contract also runs against
getrandom (`random_linux_test`), the simulator (`simulation_contracts_test`) and
RDRAND under KVM (`entropy_contract_qemu`).

## Benchmarks
`random_bench`, linux-clang (RelWithDebInfo), Intel Core i7-4810MQ (Haswell, 2.8 GHz,
schedutil, not pinned), 2026-12-07: SipHash-2-4 of a 16-byte four-tuple 47-51 ns,
`generator::next()` 38-43 ns, `below(2001)` 39-43 ns. Used per connection setup and per
DHCP/mDNS event, not per packet.
