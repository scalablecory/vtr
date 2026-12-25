# estimation tests

The evidence behind the Verification summary in `../README.md`. The mutations are in
`mutations.json`
(`tools/mutate.py --spec libraries/time/estimation/tests/mutations.json`).

## estimation_clock_filter_test

`tests/estimation_clock_filter_test.cpp` (8 cases). `clock_filter` equals the textbook
recursion (covariance form, no factors) in decimal arithmetic of 50 digits, over 20 steps
of 0 s to a day, to 1e-11 of its spread: `tests/clock_filter_reference.py` prints
`tests/clock_filter_golden.inc`.

How often the truth is within what it says is counted on 2000 made-up clocks of the kind
`plain_crystal`, readings each minute for an hour and then none for an hour: after 3 and
60 minutes, after the hour without readings, and for the rate. Each has to hold 93.9% to
96.9%; two standard deviations are 95.4%.

A clock that is set by a second is believed with the eighth reading; readings that cannot
be are left out for as long as a good one comes in between; the limit is at five standard
deviations, tried 1 in 10,000 to each side; readings and times that are no number are
counted and change nothing.

## estimation_test

`tests/estimation_test.cpp` (12 cases): the UD filter equals a Joseph-form reference over
100 random 3-state systems and 200 steps each (states, innovation variances and
covariances to 1e-8 relative); stays positive definite over 10^5 updates with covariances
spanning 30 decades; is NIS-consistent on a simulated clock and keeps the true phase
within 3 sigma 99% of the time; `fit_noise` recovers r and q1 within 30% and q2 within a
factor 2.5 from the exact Allan variances (`stability`) of a simulated clock with 2^17
samples, and exactly from model points with three spoiled (negative, zero, NaN), not ok
with five spoiled; the holdover prediction variance matches 400 Monte Carlo runs within
20%; exact line fits are exact on exact data and a sliding window equals a fresh fit; the
weighted line equals QR least squares; RLS identifies and tracks parameters and does not
wind up; the alpha-beta-gamma filter tracks a quadratic phase.
