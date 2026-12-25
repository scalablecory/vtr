# wide-text

Status: experimental (0.1.0). Decision 0253.

Names: target `vtr::wide-text`, include `<vtr/wide/text.hpp>`, namespace `vtr::wide`
(shared with `wide`).

The decimal text of `wide`'s numbers: `text(value)`, an object that holds the characters,
and `from_text<uint256>(text)`, which reads one and refuses what is none. It is a
component of its own so that a program that only calculates with `wide` does not need
`charconv`, whose text type, grammar and errors these are. [USAGE.md](USAGE.md) shows it
in use.

- `text` has room for every value of its width, so it cannot fail; up to 832 bits.
- `from_text` takes the whole text, by `charconv::to_integer`'s rules, for any width.
- Both work in constants, allocate nothing and throw nothing.

API: `vtr/wide/text.hpp`.

Untrusted input: `from_text`, fuzzed by `wide_text_fuzz`.
Footprint gate: `wide-text_footprint`.

## Ownership, cancellation, allocation

Values only. No allocation, no I/O. The characters live in the object that `text` returns.

## Limits and frames

- `text`: widths up to 832 bits, since a `charconv::text` has at most 255 characters;
  `wide::to_chars` writes wider numbers. The object takes 80 bytes for a `uint256`.
- `from_text`: the time grows with the length of the text times the width of the number.
- No coroutines, no frames.

## Known hazards

- **A view outlives its object.** `std::string_view v = wide::text(x);` points to
  characters that are gone after the line; Clang warns, GCC 14 does not. Keep the object.

## Not supported

Digits in groups, hexadecimal and other bases, a formatter for `std::format`.

## Verification

`tests/wide_text_tests.hpp`, built twice (`wide_text_test` with the native limb,
`wide_text32_test` with 32-bit limbs): random values of 64 to 832 bits, unsigned and
signed, against digits that are doubled on paper, one after another; the ends of each
range and one step past them; every power of ten up to 77 zeros, and its neighbours; every
wrong character at every place, also behind too many digits; constants. `wide_text_fuzz`
checks the grammar, the refusals and the way back at 128 and 192 bits. Mutations:
`tests/mutations.json`.

## Benchmarks

`benchmarks/wide_text_bench.cpp` (`wide_text_bench`): 2026-12-25, AMD Ryzen 9 5950X under
WSL2, linux-clang (clang 20, optimized), not pinned, under the measurement lock at a
1-minute load of 0.94 to 1.14, `tools/bench/collect.py --runs 5`:

| 256 bits | ns |
|---|---|
| write 78 digits | 139.4 |
| write 5 digits | 22.2 |
| read 78 digits | 51.2 |
| read 5 digits | 5.7 |
