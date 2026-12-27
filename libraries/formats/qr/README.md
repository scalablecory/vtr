# qr

Status: experimental (0.1.0).

Names: target `vtr::qr`, include `<vtr/qr/...>`, namespace `vtr::qr`.

QR codes (ISO/IEC 18004:2015) for a text that a phone's camera opens: a link, an address.
A text known at compile time costs a program only its modules; one known at run time is
encoded on the stack, with no heap. It depends only on `core`. It draws nothing (the
caller draws the modules, with a quiet zone) and reads no QR codes.
[USAGE.md](USAGE.md) shows it in use.

- One byte-mode segment, at error correction level L, M, Q or H, in the smallest of
  versions 1 to 40 that holds it, or no smaller than a given version.
- The mask the standard's penalty rules choose, or one the caller names.
- Everything `constexpr`; `qr::fixed<"text">` is a symbol built while compiling.
- A symbol sized by its largest version, a bit a module: a program that encodes only short
  links holds a small one.

API: `vtr/qr/qr.hpp` (`encode`, `fixed`, `symbol`, `modules`, `options`, `ecc`,
`byte_capacity`, `version_for`, `size_of`).

```cpp
constexpr const auto& name = vtr::qr::fixed<"http://vtr.local">; // built by the compiler
const std::optional<vtr::qr::symbol<3>> code = vtr::qr::encode<3>(url);
if (code)
  for (int y = 0; y < code->size(); ++y)
    for (int x = 0; x < code->size(); ++x)
      draw(x, y, code->dark(x, y)); // and four light modules around it
```

Examples: `examples/qr_first.cpp` (a fixed link and one made at run time, printed),
`examples/qr_lease.cpp` (a code encoded again when its address changes).

Standards: ISO/IEC 18004:2015 (QR Code bar code symbology specification), Model 2.

Untrusted input: any bytes of any length as the text; fuzzed by `qr_encode_fuzz`.
Footprint gate: `qr_footprint`.

## Files

- `include/vtr/qr/qr.hpp`: `ecc`, `options`, `symbol`, `encode`, `fixed`, the capacities.
- `include/vtr/qr/detail/tables.hpp`: the standard's tables (blocks and error correction
  codewords per version and level, alignment pattern centres).
- `include/vtr/qr/detail/reed_solomon.hpp`: arithmetic in GF(256) and the error
  correction codewords of a block.
- `include/vtr/qr/detail/patterns.hpp`: the function patterns, format and version
  information, the codewords' placement and the masks.
- `include/vtr/qr/detail/penalty.hpp`: the penalty rules' score of a masked symbol.
- `include/vtr/qr/detail/encode_impl.hpp`: the bit stream, the blocks interleaved, the
  mask chosen, and `encode`'s body.
- `tests/qr_vectors.hpp`: symbols from an independent encoder, written by
  `tests/make_vectors.py` ([tests/README.md](tests/README.md)).

## Ownership, cancellation, allocation

`encode` borrows the text for the call and returns a symbol by value; it allocates
nothing, and works in arrays on its stack whose size its version bound sets ("Limits and
frames"). A `symbol<V>` holds `(17 + 4 V)^2` bits whatever the version it holds: 106
bytes of modules at 3, 3,917 at 40.
`fixed<...>` is a constant of its own version's size. Nothing suspends: there is nothing
to cancel. Every function is safe to call from any thread.

### Errors

Nothing throws. A text longer than `byte_capacity(V, level)` is `std::nullopt`: a peer's
or a user's text chooses it, so it is a value. `options` out of range (`valid()` false,
or a `min_version` past V) is a contract violation, and panics.

## Limits and frames

- Versions 1 to 40, at most 2,953 bytes (40-L), as Table 7 has.
- A symbol of at most V: its version bound is a template argument, chosen by the caller;
  `encode` returns `std::nullopt` for a text it does not hold.
- `fixed` in a constant expression: Clang's default limit on a constant expression's
  steps (`-fconstexpr-steps`, 1,048,576) holds up to version 4 (62 bytes at M, 78 at L);
  a larger text needs that limit raised (GCC's default holds every version). The cost is
  in the penalty rules, which run over all eight masks.
- `encode`'s frame, beside the symbol it returns, measured with `-fstack-usage` on x86-64
  (`encode_bytes`; Clang 20 and GCC 14 at `-O2`, GCC at `-Og` within 50 bytes): 456 bytes
  at version bound 3, 1,624 at 10, 14,696 at 40. A small core's stack takes a bound of 10
  or less.
- No coroutines.

## Known hazards

None known: the encoder has no state between calls, reads only the text's bytes, and
every input either gives a symbol or `std::nullopt`, which `qr_encode_fuzz` checks.

## Not supported

- Numeric, alphanumeric and kanji modes, mixed segments, ECI, Structured Append (a text in
  them is still a correct byte-mode symbol, only larger), Micro QR and rMQR.
- Reading a QR code.
- Drawing: the caller draws, with a quiet zone of four modules (5.3.8).

## Verification

Test by test: [tests/README.md](tests/README.md).

- The standard's worked examples (the error correction codewords of Annex I, the format
  and version information of Annexes C and D, the capacities of Table 7) and the penalty
  rules, rule by rule: `qr_test` (14 cases).
- 328 symbols of python-qrcode's encoder at every version and level, module for module
  under the same mask; the chosen mask is the penalty rules' lowest, and the chosen
  masks' agreement with libqrencode and python-qrcode; the masks chosen as a constant
  expression chooses them and as run time does, the same: `qr_vectors_test` (4 cases).
- A run-time and a compile-time symbol equal; a freestanding build at run time and in a
  constant expression (`tests/freestanding/data_probe.cpp`).
- Random text, level, mask and version bound: `qr_encode_fuzz`.
- The guide's programs: `qr_first_runs`, `qr_lease_runs`.
- Mutations: `tests/mutations.json`.

## Benchmarks

2026-12-26, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads), linux-clang (Clang 20,
optimized), not pinned, under the measurement lock (1-minute load 0.96 to 0.96);
`tools/bench/collect.py --runs 5 qr_bench`, fastest median of five:

| Benchmark | ns/op |
|---|---|
| `http://192.168.100.31` at 2-M, the mask chosen | 121,174 |
| `http://192.168.100.31` at 2-M, mask 0 given | 7,711 |
| 1,476 bytes at 40-L, the mask chosen | 6,388,667 |

The penalty rules take most of the time: eight masks, each scored over every row, column
and 2 x 2 block.
