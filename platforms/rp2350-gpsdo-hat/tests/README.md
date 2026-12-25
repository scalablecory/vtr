# rp2350-gpsdo-hat tests

The evidence behind the Verification summary in `../README.md`. The mutations are in
`mutations.json`
(`tools/mutate.py --spec platforms/rp2350-gpsdo-hat/tests/mutations.json`); each names the
case it fails. The whole twin test takes 4 seconds on linux-gcc.

## gpsdo_hat_byte_ring_test

`tests/rp2350_gpsdo_hat_byte_ring_test.cpp`: the pump from the frame queue to the Pi's
SPI, against a FIFO of the PL022's depth: a frame longer than the FIFO arrives in order,
and the pump says when bytes still wait (ATTN stays up).

## gpsdo_hat_pi_test

`tests/rp2350_gpsdo_hat_pi_test.cpp`: what the board and the Pi say to each other, read by
`hatproto`'s `text_reader` as a program on the Pi reads it.

- the count of each of 7,199 seconds is within 0.76 ns of the simulator's own count;
- a clock that stops gives no count, and begins again from 0;
- a clock of another frequency than the one agreed gives none, and nor does a second in
  which a converter lost edges;
- every command, each bound of its argument, and each reason for a refusal; what is no
  command is not answered;
- a delay longer by 500 ns: the time told moves by 499.9 ns at once and the output by
  502.8 ns as the loop steers, the loop stays locked, and no receiver is blamed;
- the outputs' controller gets the read-backs of the second that ended.

Not covered: a clock that is off by a multiple of 100 Hz (`pi_clock.hpp` says why it
passes for the right one), and the board's own UART and PIO.

## gpsdo_hat_commands_fuzz

`fuzz/commands_fuzz.cpp`: the Pi's bytes into `command_lines` and the parser. Each line
that comes out stands in the input, and the same lines come out however the bytes are cut.

## gpsdo_hat_twin_test

`tests/twin_test.cpp` (linux-gcc), from power-on, each scenario its own seed; the bounds
are L8's, from the model's figures:

- lock at 3310 s (predicted 3167 s, bound 3467 s); ratio learned within 3 sigma; 9 PPS
  samples refused by the loop's gate, no result unpaired, no window discarded; one epoch
  and one `$PVTRT` a second;
- locked 2 h: phase rms 1.10 ns (bound 5.9 ns), mean -0.40 ns (bound 4.7 ns); the
  ensemble within its 3 sigma 99.8% of seconds, and within the `good_to()` that the host
  reads 97.5%;
- a 2 h GNSS outage: drift 168 ns (3 sigma 571 ns); recovers to lock without a step;
- a 300 ns receiver time jump: quarantined, followed without a phase step;
- a stuck then an empty converter: 600 PPS refused, 66 600 windows discarded, held over,
  recovered;
- a converter that lost its settings, each of the two in turn: started again at that
  second's end, RSTIDX released again, every edge measured in the next second;
- a converter without edges, then one that does not answer: the first is left alone, the
  second counted once a second, and the next PPS is used when it is back;
- a result that waited in a FIFO from before the common index 0: dropped;
- an OCXO frequency step of 1e-10: worst excursion 23.8 ns (bound 107 ns);
- a DAC write cut short on the bus: rewritten the next second.

## Surviving mutants

- Learning the coarse-to-fine ratio in every mode, not only warm-up and lock
  (`measurement.hpp`, the mode test before the actuator's fit), still passes. Not
  equivalent but untested: the twin's DAC gain error is too small for acquisition to leak
  into the fit within the lock case's bounds.
