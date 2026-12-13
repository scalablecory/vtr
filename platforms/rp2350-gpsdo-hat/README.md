# rp2350-gpsdo-hat

Status: experimental (0.1.0). Plan: `plan/adhoc/gpsdo-hat.md`, items F3 and F4.

The GPSDO HAT's firmware: a vtr image for the HAT's RP2350 (Cortex-M33, Secure), with no
vendor SDK and no RTOS, on the constrained profile's compiler and the single-core rule.
This directory is its composition root. The composition is portable and templated over a
board, so the same code runs on three boards:
- the RP2350 (`rp2350_board<mmio_buses>`, the image `gpsdo_hat_fw`);
- the chip's register models (the same board over model buses: item F5);
- the simulated twin (`tests/twin.hpp`, item F4): the drivers' register models on
  simulated buses, behind which `clocksim/hat.hpp` (item L8) runs the HAT's clocks.

Untrusted input: the receiver's UART bytes (`nmea_stream_fuzz`) and the converters' and sensors' register reads (`sciosense_as6500_fuzz`, `ti_tmp117_fuzz`)
Footprint gate: `gpsdo_hat_fw_footprint` (qemu-cortex-m)

## The composition

Each second (`firmware::end_second`), after the receiver's report of the second's PPS:
1. The converters' results, drained on their INTERRUPTs (`service_converters`), each
   paired in order with its input's next coarse window from the PIO, become reference
   time through each AS6500's code-density table (`gpsdo::tdc_converter`), which the
   TCXO's edges train.
2. The GNSS PPS becomes a phase sample with the qErr of the receiver's `$PSTMPPSDATA`
   (`receiver_link`); the TCXO's edges are unwrapped (`gpsdo::frequency_phase`).
3. The disciplining loop (`gpsdo::discipline`, told the OCXO's TMP117) asks for a
   frequency change; the two-DAC actuator (`servo::two_dac_actuator`) turns the total
   into codes, written to both DAC8830s every second (they cannot be read back).
4. The N-clock ensemble (`gpsdo::clock_ensemble<2>`: GNSS and the TCXO against the OCXO)
   runs alongside from the first lock.
5. The outputs' controller is called (the L6 seam, below).
6. The host is told: an `epoch` frame on the binary channel, `$PVTRT` every second and
   `$PVTRS` every 10 s and on any change, on the UART (`host_link`).

`start()` brings the devices up through their drivers: the OCXO's power only once the Pi
has booted (interfaces.md's rule), both DACs at the stored centre, both AS6500s configured
and RSTIDX released, the TMP117s converting once a second. A device that does not answer is
retried each second; the loop runs once the OCXO is on and the converters are indexed.

The L8 findings it applies (`config.hpp`, `measurement.hpp`):
- the CUSUM threshold is 15, not gpsdo's default 8 (about nine false steps a day at 1 Hz);
- the actuator learns its coarse-to-fine ratio only in warm-up and lock, from one
  deliberate coarse step late in the warm-up;
- the converter tables train on 2^24 TCXO edges (about 46 h at 100 arms a second), and
  until then the ensemble weights the TCXO as untrained (40 ps of white PM, not 20).

### The L6 seam

`outputs.hpp`: the firmware's second template parameter, a type satisfying
`outputs_controller`:
`outputs_report second(const outputs_input&) noexcept`. It is called once a second after
the loop with the second's report (the loop's state and codes, the ensemble's time against
the OCXO) and the read-back edges in reference time (TDC1.2, the ensemble PPS; TDC2.2, the
Si5340's OUT2), and returns the ensemble PPS's offset from ensemble time, which the epoch
and `$PVTRT` carry. The controller owns its devices (the PIO placer, the Si5340 driver);
the platform constructs it and hands it to `firmware`. Until L6 lands it is `no_outputs`,
which links nothing.

## Files

- `include/vtr/gpsdo_hat/config.hpp`: the design values, the inputs and their channels,
  the loop's, actuator's and ensemble's configurations.
- `include/vtr/gpsdo_hat/measurement.hpp`: the measurement core (captures to codes).
- `include/vtr/gpsdo_hat/receiver.hpp`: the receiver's NMEA stream.
- `include/vtr/gpsdo_hat/host.hpp`: the host's epoch frames and text sentences.
- `include/vtr/gpsdo_hat/outputs.hpp`: the L6 seam.
- `include/vtr/gpsdo_hat/firmware.hpp`: the composition over a board (`hat_board`).
- `include/vtr/gpsdo_hat/rp2350_board.hpp`: the RP2350 as that board.
- `src/startup.cpp`: the vector table, the IMAGE_DEF block, reset.
- `src/runtime.cpp`: the C memory functions, panic, terminate.
- `src/main.cpp`: the image's polled run loop.
- `link.ld`: flash at 0x10000000 (XIP), SRAM at 0x20000000, the budget asserts.

## Ownership, interrupts, allocation

Nothing allocates: the board and the firmware are constructed in .bss by `main.cpp`
(no static constructors), and every queue is a fixed ring. No interrupt is enabled; the
run loop polls on the single core (`poll`, `service_converters`, `service_receiver`,
`second_due`, `end_second`), so nothing is shared with a handler. The drivers' waits are
bounded busy-waits on timer0.

## The image and its budget

`gpsdo_hat_fw.elf` (preset `qemu-cortex-m`, `-Os`): flash 80.2 KiB of its 256 KiB
(text 66.2 KiB, rodata 13.5 KiB), RAM 70.4 KiB of its 128 KiB (bss 53.8 KiB, of which the
two code-density tables are 16 KiB, and a 16 KiB stack). `link.ld` fails the link past
either budget. The footprint gate checks that the image holds the composition and the
chip's drivers, and nothing of the twin, the simulated buses, another machine, a heap or a
static constructor.

## Not supported

- Running on the chip, or on QEMU: the RP2350 has no QEMU model; item F5 runs the board
  over the register models on `qemu-cortex-m`. The board's PIO, DMA and timer use is
  untested.
- The Pi's commands (`$PVTRC`, `config` frames), firmware update, the cross-timestamp
  messages (`cross`, `$PVTRX`) and the marker: the Pi clock is not modelled by the twin
  and its capture is not composed.
- The USB supply check before the OCXO's power (interfaces.md): no ADC driver yet.
- A watchdog: a panic halts.
- The XIN mux during warm-up: the twin's PIO counts the OCXO from the start; the board
  moves XIN to the OCXO before the PIO starts.

## Verification

`gpsdo_hat_twin_test` (linux-gcc, about 7 minutes): from power-on, each scenario its own
seed; the bounds are L8's, from the model's figures:
- lock at 3310 s (predicted 3167 s, bound 3467 s); ratio learned within 3 sigma; 9 PPS
  samples refused by the loop's gate, no result unpaired, no window discarded; one epoch and one `$PVTRT` a second;
- locked 4 h: phase rms 1.13 ns (bound 5.9 ns), mean -0.11 ns (bound 3.3 ns); the
  ensemble within its 3 sigma 99.9% of seconds;
- a 2 h GNSS outage: drift -47.6 ns (3 sigma 408 ns); recovers to lock without a step;
- a 300 ns receiver time jump: quarantined, followed without a phase step;
- a stuck then an empty converter: 600 PPS refused, 66 600 windows discarded, held over,
  recovered;
- an OCXO frequency step of 1e-10: worst excursion 21.6 ns (bound 103 ns);
- a DAC write cut short on the bus: rewritten the next second.

Mutations (`tools/mutate.py`), each failing its case: the DACs written only at start; the
coarse windows not cleared each second; the receiver's qErr ignored; the CUSUM threshold
at 4; the ensemble started before the lock. One survives: learning the coarse-to-fine
ratio in every mode, not only warm-up and lock, still passes (untested: the twin's DAC gain
error is too small for acquisition to leak into the fit within the lock case's bounds).

`gpsdo_hat_bench` (linux-clang; load 11 to 18, not a quiet machine): the measurement core
22 us a second, the whole composition on its twin 195 us a second.
