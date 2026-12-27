# qr's tests, one by one

The summary is in the component's [README](../README.md#verification).

- `qr_test` (14 cases): the standard's worked examples: the error correction codewords of
  Annex I's 1-M symbol, the format information of Annex C (M, mask 5) and the version
  information of Annex D (version 7); Table 7's byte capacities at the first and last
  versions; the version chosen for a text, and `min_version`; a text one byte past its
  version bound's capacity, and past 40-L's, refused; a mask given; options out of range
  panicking; each penalty rule on a hand-made symbol (a checkerboard scores nothing, a run
  of seven, one 2 x 2 block, rule 3's pattern at an edge, in the middle, with exactly four
  light modules on each side, with three, at twice the unit and down a column, rule 4 on a
  blank symbol); a fixed symbol equal to the same text encoded at run time, at M and at H;
  bytes and a `string_view` giving one symbol; a symbol type bounded at version 7, and one
  at 6 (which links no version information), encoding what the unbounded one does; a
  symbol's `modules` view, the same at two bounds, and a default view of size 0.
- `qr_vectors_test` (4 cases), against an independent encoder: every version 1 to 40 at
  every level, at its whole byte capacity and at about half of it, and 5-Q under each
  mask given (328 symbols), module for module under the same mask; the capacity and the
  version chosen at each; for versions up to 10, the mask chosen is the penalty rules'
  lowest; and the mask chosen on planes, as a constant expression chooses it, is the
  one chosen in place, as at run time (versions up to 10, and 40).
- `qr_encode_fuzz_replay`: the fuzz target over its corpus and edge inputs. Its first
  campaign (`tools/fuzz/campaign.py --seconds 60 --jobs 1 qr_encode_fuzz`, 2026-12-26):
  12,253 runs in 60 CPU seconds, 480 edges, clean (a run at version 40 scores eight masks
  over 31,329 modules, so runs are few).
- `qr_first_runs`, `qr_lease_runs`: the guide's programs, their output compared with
  `examples/qr_first.out` and `examples/qr_lease.out`.

## The independent encoders

`qr_vectors.hpp` is written by `make_vectors.py` from python-qrcode 7.4.2 (the
distribution's `python3-qrcode`), by hand, not in a test:
`python3 libraries/formats/qr/tests/make_vectors.py > libraries/formats/qr/tests/qr_vectors.hpp`.
For each vector it records the text's parameters, the mask python-qrcode chose and a
digest of its modules taken before python-qrcode's mask search redraws them. Each symbol
is compared under python-qrcode's own mask, so the comparison is of everything but the
choice of mask: the bit stream, the blocks, the placement, the masks and the format and
version information.

The choice of mask was compared once with python-qrcode and libqrencode 4.1.1 (through
`ctypes`, the distribution's `libqrencode4`; libqrencode's mask read from its symbols'
format information), on the 320 vectors that choose a mask:

| | agree |
|---|---|
| this library and libqrencode | 260 of 320 |
| python-qrcode and libqrencode | 190 of 320 |
| this library and python-qrcode | 184 of 320 |

Encoders differ in how they read rule 3 (7.8.3.1), whose table states a ratio and a light
area of four units "on either side": python-qrcode counts a pattern only of one module's
unit, only inside the symbol, and takes rule 4 rounded down; this library, as libqrencode
nearly does, counts a pattern of any unit, with the quiet zone as the light area, once
for each side that has one. Every such symbol is valid: a reader reads any mask. So the
tests hold the choice to the penalty rules as written here (the argmin case, and each
rule's hand-made case), not to another encoder's choice, which `qr_vectors_test` prints.

The symbols of `examples/qr_first.cpp` (`http://vtr.local` and `http://192.168.100.31`,
both 2-M, mask 6) were read back by libzbar 0.23.93 when the example was written.
