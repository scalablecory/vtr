# 0243: A chip on a bus in one line, the same on every board

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-24)
- Date: 2026-12-24
- Phase: 12m (batch 10)
- Governs: `hal/bcm2835/`, `hal/rp2350/`, `hal/sciosense/`, `hal/skyworks/`,
  `libraries/core/core/`, `libraries/io/async-io/`, `libraries/io/executor/`,
  `libraries/platform/adc/`, `libraries/platform/gpio/`, `libraries/platform/i2c/`,
  `libraries/platform/i2s/`, `libraries/platform/pwm/`, `libraries/platform/spi/`

## Context

The buses (`i2c`, `spi`, `gpio`, `pwm`, `adc`, `i2s`, `serial-bus`) were made for drivers.
A person with a board and a chip on it lays out a buffer by hand, puts bytes together,
writes a loop that drives the bus and a task that only keeps another task's result. The
guides of 12l show four defects besides:

- **A clock chip that lost its power takes a trim as before.** `set_offset` of `skyworks`
  reports success. The driver believes page 3, the chip is on page 0, and the bytes go to
  other registers: divider 2's begin at 0x18 and reach SOFT_RST, 0x1C.
- **A data line held low gives edges.** `drain` of `sciosense` reads six zero bytes as a
  valid result, and a short circuit gives 68 edges that never were.
- **On the RP2350 none of the application's lines exist.** Its I²C and SPI are the
  synchronous ones of `serial-bus`, and its pins are its own. A task written for a
  Raspberry Pi does not compile there.
- **`adc` has no error for lost samples.** The guide's program returns `fault`, whose text
  says "samples were lost, or the converter's controller failed".

The wishes are Claude's, from writing the guides, and the PC lead chose among them. The
owner has not asked for them. The target programs were written out in full before the
library, and are now the components' examples as each is built: `i2c_rooms.cpp`,
`i2c_starts.hpp` and `i2c_pi.cpp` (a Pi 3), `spi_knob.cpp`, `spi_who.hpp`,
`gpio_lamp.hpp`, `gpio_ready.cpp`, `pwm_servo.cpp`, `pwm_fan.cpp`, `adc_battery.cpp`,
`adc_average.cpp`, `skyworks_power.cpp`, `sciosense_faults.cpp`, and for a Pico 2
`rp2350_house.hpp` with `rp2350_house_pico2.cpp`.

Bounds: the concepts that the drivers implement stay as they are (decision 0088). A
program that uses none of this does not grow by a byte. The GPSDO board's firmware changes
only by the check in `drain` and by asking a silent converter for its settings.

## Alternatives

- **The calls as members of each controller's device** (`sensor.read_register<2>(0)`).
  There are four device types for I²C alone, and in a template the call is
  `sensor.template read_register<2>(0)`. A free function over the concept is written once
  and reads the same everywhere.
- **The bytes inside the operation, in the task's frame.** A task that is destroyed while
  its transaction runs takes the memory with it, and the driver goes on writing there. The
  rule that an operation owns its buffer until its end (decision 0011) is there for this.
- **The bytes inside the controller's queue.** Eight places in each, on every board, for
  programs that never use them.
- **Synchronous calls as the application's line**, since the RP2350 has them. On a Pi one
  byte at 100 kHz holds the core for 0.09 ms, and an EEPROM's page for 3 ms. The other way
  round costs nothing: a transaction that is done when it returns fits an interface that
  may wait.
- **An interrupt-driven I²C and SPI for the RP2350.** It is the better end, and a driver
  to write and test on two blocks. The application's line will not change when it comes.
- **The chips' drivers (`tmp117`, `as6500`, `si534x`, `dac8830`) as coroutines**, so that
  a Pi can use them. See "Not now".
- **A limit as an argument of each call that waits.** Every one of them takes a token, so
  one function gives a limit to all (rule 3).
- **Checking a clock chip by reading back the numerator** (the plan's suggestion). The
  chip has its power back and keeps what it is told, so the numerator reads back right and
  the plan is still gone. What shows it is a flag that a start sets (item 11).
- **Checking a clock chip by its page alone.** The driver believes page 3, a start puts
  the chip on page 0, and PAGE can be read on every page. But the manual forbids every
  register except DEVICE_READY, PAGE too, before the chip is ready, and a chip that has
  just got its power back is not. So DEVICE_READY comes first all the same, and a step has
  6 transactions instead of 8. And the page says nothing once any other call has written
  it after the start (`read_status` does), so the driver would have to keep who wrote it
  last. One look that is always the same is worth the two transactions.
- **Volts as whole microvolts.** Exact, and no person's unit. A `float` has 24 bits, more
  than any converter here, and `to_microvolts` stays for a core without a floating-point
  unit.
- **A compiler error for a missing `max_hz`.** The configuration is default-constructed in
  every driver and test. `attach` refuses 0 already.

## Decision

### Rules shared by all of them

- **1. One line for one thing, over the concept.** The new calls are free functions over
  `i2c::chip`, `spi::chip`, `adc::channel` and the like, in headers of their own. They
  return what the library returns today, a value or `error`, and throw nothing that the
  library does not throw today; phase 13j's E9 converts each library whole.
- **2. `exec::run(task, bus)` runs a task to its end and gives back its result**, in
  `<vtr/exec/run.hpp>`. With an executor it is `exec::run(time, task, bus, pins)`. Without
  a source that can sleep it asks again and again, so no program writes `no_sleep`. A
  simulated controller has a time of its own (`next_due` and `advance_to`): `run` moves
  it, in step with the executor's clock where there is one. The `exec::run` that exists
  stays. A task that can never go on panics with that text, but only where everything is
  simulated: each source tells when something is due next, all of them say never, no timer
  is armed and no task is ready. A driver of real hardware has no `advance_to`, and one
  such source is enough for `run` to wait on, for good if need be: an interrupt may still
  come.
- **3. `io::within(time, limit, call)`** gives any call that takes a token a limit. When
  the limit ended the call, the error is `timed_out`, "it did not answer in time", which
  the enumerations of `i2c`, `spi`, `gpio`, `pwm` and `adc` get, as `io::error` has it. It
  is not `timeout`, which is the controller's own bound. `canceled` stays what the program
  asked for: a second form takes the program's own token too, and whichever came first
  gives the name. A call whose enumeration has no `timed_out` does not compile, with a
  sentence that says so. The error need not be in a `std::expected`: a result with a code
  of its own, as `dns::result` has, gets one line beside its type,
  `status& outcome_of(result& r) { return r.code; }`, found by argument-dependent lookup.
  One function that returns a reference serves for reading the code and for setting it,
  where two functions could disagree. It may also return a reference to something that
  holds the code, so a `completion` names its status. The program's token comes before the
  call, so that the call, a lambda, ends the line.
- **4. The bytes on the wire are in a pool that the program names once, before the bus.**
  `chip_at` takes any `buffer_pool`: `paged_buffer_pool` where there is memory, which
  grows and is the ordinary choice, and `fixed_buffer_pool` on a small chip. The bus gives
  a buffer back at the end of the transaction, whatever became of the task. A pool
  declared after the bus panics if a buffer is still out when it goes; today that is a
  write into memory that is gone.
- **5. `vtr::from_be<T>` and `to_be`** in `<vtr/core/bytes.hpp>` make a number of an array
  of bytes and back, with `from_le` and `to_le`. The size is checked by the compiler.
  `load_be32` and its family in `<vtr/core/endian.hpp>` stay, for a place inside a longer
  buffer, given by a pointer. `crypto`, `random` and `usb`'s `scsi.hpp` have functions of
  their own that do the same; `usb`'s `get_be` and `put_be` could become these later, and
  the other two read by pointer. Nothing is swept now, and a component that has one
  spelling does not get the other: `i2c` and `spi` programs use this one only.

### The buses

- **6. `i2c`:** `chip_at(bus, buffers, address, max_hz)` gives a chip.
  `read_register<N>(chip, reg)` is one transaction with a repeated START, and
  `write_register(chip, reg, bytes)` another. `when_ready(time, limit, call)` asks again
  while the address is refused, 1 ms apart, and for nothing else. A new error, `late`,
  says "the program came too late to go on with this transfer: poll the bus more often".
  The Pi 3's controller gives it where it gives `fault` today. The text of
  `arbitration_lost` names the wire as well: "another controller took the bus, or a line
  is held low: look for a short or a missing pull-up".
- **7. `spi`:** `chip_at(bus, buffers, config)` and `command<N>(chip, byte)`: the command,
  and N bytes of answer under one chip select. `command(chip, byte, data)` sends data
  instead, as `write_register` does. `spi::silent(bytes)` is true for bytes that are all
  ones or all zeros, which is what a missing chip gives.
- **8. `gpio::button`:** `button(pin, time)` and `co_await button.pressed(stop)`. A press
  counts when the pin has been at rest for 20 ms, and once however long it lasts. The pin
  is low when pressed, or high by an argument. A button that is down at the start counts
  after it was let go. It arms the pin itself, and a pin that cannot be armed is an error
  of the first `pressed()`. **A press that came and went while nobody waited is lost**, on
  purpose: a lamp that was busy for a second should not switch three times afterwards.
  That is not so for `wait_edge`, which keeps an edge, as the guide's first lines promise.
  So the comment of `pressed()` says it, and the guide where it brings the button in.
- **9. `pwm`:** `pulse(period, width)` and `duty(hertz, part)` make a `waveform`. A tone
  is `duty(440, 0.5)`. What is no waveform (a part over 1, a rate of 0) is one that
  `apply` refuses, so there is one place to look for the error.
- **10. `adc`:** `read_volts(input)`, and `measure(input, memory, rate)` for many, which
  gives a range of volts or an error. A gap is `error::samples_lost`, a new value;
  `capture` with its flag stays, for a program that can use what came. The highest code
  means "this or more", and `volts >= adc::most_volts(input)` asks for it.

### The defects

- **11. `skyworks`:** each step of a DCO first calls `check_running`, which a program that
  seldom steps can call as well. It reads DEVICE_READY, which is the same on every page,
  then selects page 0 and reads the sticky flags. SYSINCAL is set by every start of the
  chip, and `bring_up` clears it. If it is up, or the chip is not ready, nothing is
  written and the answer is `device_error::restarted`, a new value: "the device lost its
  settings: start it again". Then the page is selected again before the numerator. A step
  has 8 transactions instead of 2, about 0.6 ms at 400 kHz by the count of clocks instead
  of 0.26. A supply that fails between the look and the update, some 0.35 ms later, is
  still seen only by the next step. A program that brings the chip up in steps of its own
  has to call `clear_sticky` at the end, as `bring_up` does.
- **12. `sciosense`:** a burst in which all four channels read six zero bytes is
  `wrong_id`, as in `start`, and gives no edge. In a sound converter that needs four edges
  within a picosecond of the same count of 0. `check()` reads the settings back:
  `restarted` when they are not what `start` wrote, `wrong_id` when they are all zeros or
  all ones. A line held high looks like four empty queues, so only `check()` sees it. The
  GPSDO board's firmware calls it for a converter that has been silent for a whole second,
  and starts that one again if it lost its settings.

### The boards

- **13. `i2c::immediate` and `spi::immediate`** make an asynchronous bus of a synchronous
  one, for what the synchronous one can do: a write, a read, or a write and then a read.
  Anything else is `unsupported`, an address probe among it, and `transferred` is not
  known after a refused byte. A transaction runs when the bus is polled, one in each poll,
  so tasks that wait for the clock get their turn between two. They ask for the shape of
  the calls and name no `serial-bus`, so the dependency rules stand. The transaction holds
  the core until it is done. The models of chips that live on the simulated `serial-bus`
  (`tmp117_model` and the others) work under them too, as a test bench for a user's own
  task.
- **14. `rp2350::gpio_bank`** has `take_input` and `take_output` with `wait_edge` and
  `wait_level`, beside the present `gpio`, and `rp2350::timer_clock` is the chip's timer
  as a clock.
- **15. The Pi 3's I²C looks at its lines.** The BSC has no sense of them: with SDA held
  low every address is acknowledged and every byte is zero, and a thermometer shows 0.00
  °C. `bsc` gets an optional last argument, the two pins as GPLEV shows them. With it the
  driver reads the level before each START, and after the STOP of a transaction that
  succeeded. The Pi is the only controller on its bus, so nothing may hold SDA at either
  moment: a chip pulls it only while the controller clocks. A chip that was cut off in the
  middle of a byte does hold it, and that is a stuck bus too. A low line is looked at
  again for one clock's time, for its slow rise, and is then `bus_stuck`. The price is two
  register reads for each transaction, against 0.3 ms on the wire, and nothing for a
  program that gives no pins. A short that comes and goes within a transaction is not
  seen. QEMU's GPLEV shows only what the program drives, so in the emulator the look is
  off, as `i2c_pi.cpp` shows. `restart_may_become_stop_start` stays in that program: QEMU
  needs it, and both of its chips keep their place across a STOP.

| the application's line | Pi 3 | Pi 5 | RP2350 | SiFive |
|---|---|---|---|---|
| `i2c::read_register` | yes | yes | yes, under `i2c::immediate` | no driver |
| `spi::command` | yes | yes | yes, under `spi::immediate` | yes |
| `button.pressed()` | yes | yes | yes, by `gpio_bank` | no driver |
| `pwm::duty`, a tone | yes | yes | no driver | no driver |
| `adc::read_volts` | the chip has no converter | yes | no driver | no driver |

"Yes" means that a driver implements the concept today. A Pi 5 has not been started
without an operating system yet, and nothing has run on an RP2350.

### Who owns the memory, and what a wait costs

| | bytes on the wire | a coroutine of its own | allocates |
|---|---|---|---|
| `read_register`, `write_register`, `command` | the program's pool, one buffer until the end | no: an object in the caller's frame | nothing |
| `read_volts` | none | no | nothing |
| `measure` | `adc::samples<N>`, the caller's | no | nothing |
| `within`, around any of them | none | no | nothing; a coroutine inside it has a frame of its own, which Clang does not put into the caller's |
| `when_ready`, `button.pressed()` | as the call inside; none | one, until it returns | its frame, from the image's frame pool; Clang puts it into the caller's |
| `exec::run` of `run.hpp` | none | no: it resumes the task that it was given | nothing |

The frame pool of a small chip is a fixed piece of its RAM (decision 0113). When it is
empty, the call throws `out_of_space`. So "allocates nothing" holds for the calls that
read and write, and not for the two that try again. The comments of those two say so. On a
Pico 2 the start-up gives the pool its memory, and the guide says how much: 32 KB held the
two tasks of `rp2350_house.hpp`, on QEMU's Cortex-M33 with simulated buses.

### Refusals side by side

| | in the program | says |
|---|---|---|
| no chip on I²C | `read_register` | `nack_address`: "nobody answers at this address: check the wiring and the address pins" |
| no chip on SPI | `command` | nothing: SPI has no acknowledgement. The bytes are all ones or all zeros, and the program asks `spi::silent` |
| a chip that answers no more | the next `read_register` | the same as no chip; the task goes on and may ask again |
| a line held low | `read_register` | `bus_stuck`: after the controller tried to free it on a Pi 5, by a look at the lines on a Pi 3 whose program gives the pins. Without them a Pi 3 reads zeros and says nothing. On the RP2350 `arbitration_lost`, whose text names the wire |
| a loop that polls too late (Pi 3) | `read_register` | `late`, when the poll between the register's number and its bytes comes later than one byte's time, 90 us at 100 kHz |
| a chip that holds the clock | `read_register` | `clock_stretch_timeout`, within the controller's bound; on the RP2350 `timeout` |
| two tasks, one bus | both lines | nothing: the transactions take turns, and none comes between a register's number and its bytes |
| two parts of a program, one address | the second `chip_at` | `in_use` |
| more calls at once than buffers | `read_register` | `no_buffer_space`, at once |
| more bytes than a buffer holds | `read_register<40>` on buffers of 16 | `invalid_argument`, with nothing sent: another try would not help. The register's number counts |
| a button whose wire touches ground | `pressed()` | one press, and then none |
| a pin that cannot be waited for | the first `pressed()` | `unsupported` |
| a voltage above the converter's | `read_volts` | the highest reading, which `most_volts` gives |
| a chip that is not ready in time | `within(...)` | `timed_out` |
| a clock chip that lost its power | `set_offset` | `restarted` |

### What needs nothing new

- **`serial-bus`.** It is the side of the chips' drivers, which have their register calls.
  It gets `restarted`, and `[[nodiscard]]` on its calls. The wishes for a second span, a
  probe and full duplex wait for a driver that needs them.
- **`i2s`.** The programs of its guide get `exec::run`, and nothing else here. A sound as
  a function of frames belongs with the audio libraries (batch 11), which have frames.
- **`ti`.** A voltage is one line of arithmetic, and the guide has it. The range check is
  the program's, because the reference voltage is the board's.

### Not now

| | what it would take | who decides |
|---|---|---|
| the chips' drivers on a Pi | `tmp117`, `as6500`, `si534x` and `dac8830` as tasks over `i2c` and `spi`, and the GPSDO firmware with coroutines, or a second face for each. A synchronous call that polls the bus inside a task would resume other tasks in the middle of it | the lead, by a record |
| PWM and ADC of the RP2350; pins, I²C and PWM of the SiFive | a driver each, with its model | the lead, in the hardware phases |
| `chip.hold()`, a chip select across transactions | a change of the `spi` concept and of every controller | the lead, when a chip needs it |
| a ClockBuilder export as text, `chip.poll(now)`, `slide` | a parser of file input with its fuzz target, and a state machine for the start | the lead, in a batch of `skyworks` |

## Consequences

An application's task is the same text on the bench and on each board that has the driver.
The shared `run` removes the loop and the `keep` task from six guides. On the RP2350 a
transaction holds the core: 0.12 ms for a register at 400 kHz, and more for a long one,
which the header says. A buffer of the pool is 64 bytes whatever the program asks for,
since the pool keeps them a cache line apart.

Item 11 rests on the reference manual and the model: that a start leaves the sticky
SYSINCAL flag up has not been seen on a chip. Item 15 and the RP2350's faces wait for a
board as well. All three are in the plan's phases for the boards (15b and 15d).

We revisit item 13 when a program on the RP2350 has a deadline shorter than its longest
transaction, and item 8's 20 ms when a real button bounces for longer.

## Evidence

All fifteen items are built. Everything ran on simulated buses and register models, and the
Pi 3's programs on QEMU's raspi3b too. No line of it has run on a board.

What waits in the caller's frame, in bytes, over the simulated controllers:

| | 64 bits, Clang 20 | 32 bits, GCC (Arm and RISC-V) |
|---|---|---|
| `i2c` transfer, as before | 144 | 100 |
| `read_register<2>` | 152 | 104 |
| `spi` transfer, as before | 168 | 124 |
| `command<3>` | 176 | 128 |
| `within` around `read_register<2>` | 272 | 176 |
| `adc` read, as before | 112 | 64 |
| `read_volts` | 120 | 68 |
| `measure`, 8 samples | 136 | 76 |
| frame of `when_ready` around `read_register<2>` | 240 | 248 |
| frame of `button.pressed()` | 288 | 224 |

A program that reads one register once over the simulated bus, as an object file (code and
constants, then data): on qemu-cortex-m 13,962 + 316 bytes with the calls from before and
13,679 + 332 with these; on qemu-riscv32 17,104 + 320 and 16,646 + 336; on kvm-x86_64
26,639 + 672 and 26,854 + 720. Zeroed data is the same.

One register read of two bytes takes 943 instructions with the calls from before and 1117
with `read_register` (Clang 20), 1600 and 1929 (GCC 14), by `tools/perf/insn.py` on
`i2c_bench`. The difference is the copy out of the buffer and the bookkeeping around it. A
byte on the wire at 400 kHz takes 22 us.

`hello_minimal` and `hello_web` are the same on kvm-x86_64 and qemu-aarch64, symbol by
symbol. The GPSDO board's firmware got 32 bytes more code from item 12, 44 in `drain` and
16 fewer in `start`, and 392 more with the question to a silent converter. Two programs for
a Pi 3 that give `bsc` no pins (`kernel_bus_demo`, `kernel_bus_irq_demo`) have the same
sections as before item 15.

The contract suites run on the RP2350's new faces, over the register models. `gpio_bank`
passes all of GPIO's. `i2c::immediate` passes I²C's but for the cases that need three
segments, a probe or `transferred` (`repeated_start`, `probe`, `nack_data`,
`arbitration`), and `spi::immediate` passes SPI's but for `read_bytes` with a fill byte
and `exchange`.

Not measured: a DCO step's time on a model. The 0.6 ms above is a count of clocks.
