# oscillator tests

The evidence behind the Verification summary in `../README.md`. The mutations are in
`mutations.json`
(`tools/mutate.py --spec libraries/time/oscillator/tests/mutations.json`).

## oscillator_crystal_test

`tests/oscillator_crystal_test.cpp` (8 cases). `crystal` equals the textbook recursion
(covariance form, in SI units) in decimal arithmetic of 50 digits over 16 comparisons, at
three temperatures each, to a millionth of its spread: `tests/crystal_reference.py` prints
`tests/crystal_golden.inc`.

How often the true rate is within what it says: 200 made-up crystals in each row, a week
of comparisons each ten minutes, a thermometer that jitters by 0.1 K, asked at 0, 5, 10,
15, 20 and 25 C at the end of the week. The last column is what 19 of 20 crystals stayed
within at 5 C. linux-gcc:

| comparisons good to | the place | within, of 1200 | wrong at 5 C, seconds a day |
|---|---|---|---|
| 0.01 ms | 9 to 25 C | 1139 (94.9%) | 0.002 |
| 0.01 ms | a cellar, 11.7 to 12.3 C | 1200 | 0.149 |
| 0.01 ms | a cellar, always 12 C | 1199 | 0.809 |
| 1 ms | 9 to 25 C | 1141 (95.1%) | 0.005 |
| 1 ms | a cellar, 11.7 to 12.3 C | 1200 | 0.035 |
| 1 ms | a cellar, always 12 C | 1199 | 0.746 |
| 50 ms | 9 to 25 C | 1186 (98.8%) | 0.081 |
| 50 ms | a cellar, 11.7 to 12.3 C | 1190 | 0.264 |
| 50 ms | a cellar, always 12 C | 1200 | 0.283 |

In a place that is always as warm, the range is about 1.1 seconds a day to each side at 5
C. What the thermometer's jitter may have hidden is allowed for in full there; without
that allowance the range held 0.1% to 19% of the time with good comparisons.

## oscillator_steadiest_test

`tests/oscillator_steadiest_test.cpp` (6 cases). Over 9000 seconds in which first one
oscillator and then the other gets worse, `steadiest<2>` gives each second the choice of
`selector` over `pps_statistics<7, 1024>`, and the same deviation to the bit.

## oscillator_test

`tests/oscillator_test.cpp` (8 cases): the windowed ADEV of two simulated oscillators of
opposite character (quiet at 1 s but wandering; noisy at 1 s but steady) tells them apart
at 1 s and 512 s, and white FM's ADEV is its q within 10%; the selector picks each for its
averaging time, keeps its first choice between two of the same kind (one switch in 3400)
and chooses none without 30 terms; a dropout restarts the windows (a 10 us jump across it
is not seen); the telemetry export (24 metrics for 3 factors); the model separates aging
(2e-15/s) from a 3e-10/K tempco over a +-2 K swing, and at constant temperature learns the
aging without a tempco; the PPS loop (`gpsdo::discipline`) on a simulated OCXO, seeds 22
and 23 (the noisiest of 21 to 28), locks at 1140 and 1152 s (bound 1500 s), holds 0.58 and
0.69 ns rms from 1 h to 4 h (bound 1 ns) with an output ADEV(128 s) of 5.7e-12 and 3.4e-12
(bound 8e-12; decision 0058 as amended); with one pulse in 200 missing, ADEV is reported
up to 64 s and not at 128 s (the limit decision 0058 states).
