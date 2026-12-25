# rp2350-gpsdo-hat

Status: experimental (0.1.0). Plan: `plan/adhoc/gpsdo-hat.md`, items F3 and F4.
How far each function of the board has come:
[its support page](../support/rp2350-gpsdo-hat.md).

The GPSDO HAT's firmware: a vtr image for the HAT's RP2350 (Cortex-M33, Secure), with no
vendor SDK and no RTOS, on the constrained profile's compiler and the single-core rule.
This directory is its composition root. The composition is portable and templated over a
board, so the same code runs on three boards:
- the RP2350 (`rp2350_board<mmio_buses>`, the image `gpsdo_hat_fw`);
- the chip's register models (the same board over model buses: item F5);
- the simulated twin (`tests/twin.hpp`, item F4): the drivers' register models on
  simulated buses, behind which `clocksim/hat.hpp` (item L8) runs the HAT's clocks.

Untrusted input: the Pi's UART bytes (`gpsdo_hat_commands_fuzz`, `hatproto_command_fuzz`), the receiver's (`nmea_stream_fuzz`) and the converters' and sensors' register reads (`sciosense_as6500_fuzz`, `ti_tmp117_fuzz`)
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
5. Where the count of the Pi's clock stood when the second began is worked out from the
   edges around that instant (`pi_clock_counter`).
6. The outputs' controller is called (the L6 seam, below).
7. The host is told: an `epoch` frame on the binary channel; on the UART `$PVTRT` and
   `$PVTRX` every second and `$PVTRS` every 10 s and on any change (`host_link`).

Between the seconds it does what the Pi asks (`service_host`; the commands are in
`design/hardware/gpsdo-hat-protocol.md`): `OUTPUT` for its three sentences, `DELAY`,
`BAUD`. Each is answered with `OK`, or with `ERR` and the reason. A new `DELAY` is no
fault of the receiver's: the loop and the ensemble are told that their zero moved, the
host has the new time in the next second, and the outputs follow as slowly as the loop
steers.

`start()` brings the devices up through their drivers: the OCXO's power only once the Pi
has booted (interfaces.md's rule), both DACs at the stored centre, both AS6500s configured
and RSTIDX released, the TMP117s converting once a second. A device that does not answer
is retried each second; the loop runs once the OCXO is on and the converters are indexed.
Results from before the common RSTIDX release are dropped, and counted as unpaired.

A converter whose supply alone failed comes back without its settings, and says nothing.
So at a second's end `firmware` asks each converter that gave no result in the whole
second (`as6500`'s `check()`, one transfer). One without its settings is configured again
at once, RSTIDX is released again for both, and `converter_restarts` counts it: it costs
the second in which it happened. One that does not answer is `converter_absent`, once a
second; the other one goes on. One that only has no edges is left alone.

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
- `include/vtr/gpsdo_hat/pi_clock.hpp`: the count of the Pi's clock when a second begins.
- `include/vtr/gpsdo_hat/commands.hpp`: the Pi's `$PVTRC` lines out of its bytes.
- `include/vtr/gpsdo_hat/receiver.hpp`: the receiver's NMEA stream.
- `include/vtr/gpsdo_hat/host.hpp`: the host's epoch frames and text sentences.
- `include/vtr/gpsdo_hat/outputs.hpp`: the L6 seam.
- `include/vtr/gpsdo_hat/firmware.hpp`: the composition over a board (`hat_board`).
- `include/vtr/gpsdo_hat/byte_ring.hpp`: the board's byte queues and the pump into a
  transmit FIFO.
- `include/vtr/gpsdo_hat/rp2350_board.hpp`: the RP2350 as that board.
- `src/startup.cpp`: the vector table, the IMAGE_DEF block, reset.
- `src/runtime.cpp`: the C memory functions, panic, terminate.
- `src/main.cpp`: the image's polled run loop.
- `link.ld`: flash at 0x10000000 (XIP), SRAM at 0x20000000, the budget asserts.

## Ownership, interrupts, allocation

Nothing allocates: the board and the firmware are constructed in .bss by `main.cpp` (no
static constructors), and every queue is a fixed ring. No interrupt is enabled; the run
loop polls on the single core (`poll`, `service_converters`, `service_receiver`,
`service_host`, `second_due`, `end_second`), so nothing is shared with a handler. The
drivers' waits are bounded busy-waits on timer0.

## The image and its budget

`gpsdo_hat_fw.elf` (preset `qemu-cortex-m`, `-Os`): flash 90.9 KiB of its 256 KiB
(text 74.5 KiB, rodata 13.6 KiB), RAM 70.4 KiB of its 128 KiB (bss 54.1 KiB, of which the
two code-density tables are 16 KiB, and a 16 KiB stack). `link.ld` fails the link past
either budget. The footprint gate checks that the image holds the composition and the
chip's drivers, and nothing of the twin, the simulated buses, another machine, a heap or a
static constructor.

Doubles are software: libgcc's for ARMv6-M, and an integer root for `fmath::sqrt`. The
chip's double-precision coprocessor is not used, and no compiler flag would use it:
compilers do not emit its instructions (`design/hardware/gpsdo-hat-research/f1-rp2350.md`,
section 3, from the datasheet's 3.6.2). A program calls it itself: 6 cycles for an
addition, 17 for a multiplication, 51 for a division and 49 for a root, subnormal numbers
taken as zero. `-mfpu=fpv5-d16` would emit instructions that this core does not have. At
one update a second the clocks need about a hundredth of a core without it
(`libraries/time/gpsdo/README.md`, "Benchmarks").

## Not supported

- Running on the chip, or on QEMU: the RP2350 has no QEMU model; item F5 runs the board
  over the register models on `qemu-cortex-m`. The board's PIO, DMA and timer use is
  untested.
- What the Pi asks for on the binary channel (`config` frames, firmware update), the
  `cross` frame and the marker. On the UART, `SAVE` and `SURVEY` are refused, so a delay
  or a rate lasts until the board starts again.
- A Pi clock whose frequency is wrong by a multiple of 100 Hz: it is counted as if it were
  the 100 kHz agreed (`pi_clock.hpp`). Most wrong ones give no count.
- The USB supply check before the OCXO's power (interfaces.md): no ADC driver yet.
- A watchdog: a panic halts.
- The XIN mux during warm-up: the twin's PIO counts the OCXO from the start; the board
  moves XIN to the OCXO before the PIO starts.

## Verification

`gpsdo_hat_twin_test` (linux-gcc, 4 seconds) runs the composition on its twin from
power-on, each scenario its own seed, against L8's bounds: acquisition to lock, 2 hours
locked, a 2-hour GNSS outage, a receiver time jump, a stuck then an empty converter, one
that lost its settings and one that is not there, an OCXO frequency step and a DAC write
cut short on the bus. The measured figures are in
`tests/README.md`; the mutation specs are in `tests/mutations.json`, and one surviving
mutant (the ratio learned in every mode) is in `tests/README.md`.
`gpsdo_hat_pi_test`: the count told for each second against the simulator's own (within
1 ns over two hours), a clock that stops or is the wrong one, and the Pi's commands.
`gpsdo_hat_byte_ring_test`: the frames to the Pi stay in order through a full FIFO.

`gpsdo_hat_bench` (linux-clang, optimized; 2026-12-25, AMD Ryzen 9 5950X, under the
measurement lock on a quiet machine, 1-minute load 0.97 to 1.26,
`tools/bench/collect.py --runs 5 gpsdo_hat_bench`, fastest median of five): the
measurement core 2.9 us a second, the whole composition on its twin 35.1 us, and counting
the Pi's clock 2.0 us. On an Intel Core i7-4810MQ on 2026-12-16, with the firmware of that
day, the first two were 9.1 and 127.8 us.
Counted with `tools/perf/insn.py` (linux-clang): 39,842 and 462,987 instructions a second,
and 20,839 to count the Pi's clock, beside the converter's work for its 100 edges.
