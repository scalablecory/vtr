# rp2350-gpsdo-hat tests

The evidence behind the Verification summary in `../README.md`. The mutations are in
`mutations.json` (`tools/mutate.py --spec platforms/rp2350-gpsdo-hat/tests/mutations.json`);
each names the case it fails. The whole twin test takes 7 seconds on linux-gcc.

## gpsdo_hat_byte_ring_test

`tests/rp2350_gpsdo_hat_byte_ring_test.cpp`: the pump from the frame queue to the Pi's
SPI, against a FIFO of the PL022's depth: a frame longer than the FIFO arrives in order,
and the pump says when bytes still wait (ATTN stays up).

## gpsdo_hat_twin_test

`tests/twin_test.cpp` (linux-gcc), from power-on, each scenario its own seed; the bounds
are L8's, from the model's figures:

- lock at 3310 s (predicted 3167 s, bound 3467 s); ratio learned within 3 sigma; 9 PPS
  samples refused by the loop's gate, no result unpaired, no window discarded; one epoch
  and one `$PVTRT` a second;
- locked 4 h: phase rms 1.13 ns (bound 5.9 ns), mean -0.11 ns (bound 3.3 ns); the
  ensemble within its 3 sigma 99.9% of seconds;
- a 2 h GNSS outage: drift -47.6 ns (3 sigma 408 ns); recovers to lock without a step;
- a 300 ns receiver time jump: quarantined, followed without a phase step;
- a stuck then an empty converter: 600 PPS refused, 66 600 windows discarded, held over,
  recovered;
- a converter that lost its settings, each of the two in turn: started again at that
  second's end, RSTIDX released again, every edge measured in the next second;
- a converter without edges, then one that does not answer: the first is left alone, the
  second counted once a second, and the next PPS is used when it is back;
- a result that waited in a FIFO from before the common index 0: dropped;
- an OCXO frequency step of 1e-10: worst excursion 21.6 ns (bound 103 ns);
- a DAC write cut short on the bus: rewritten the next second.

## Surviving mutants

- Learning the coarse-to-fine ratio in every mode, not only warm-up and lock
  (`measurement.hpp`, the mode test before the actuator's fit), still passes. Not
  equivalent but untested: the twin's DAC gain error is too small for acquisition to leak
  into the fit within the lock case's bounds.
