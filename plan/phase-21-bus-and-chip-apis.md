# Phase 21: APIs from their examples, buses, chips and boards

The part of [phase 12m](phase-12m-apis-from-examples.md) for the machine, the buses,
processors, chips and device drivers, and the board support pages of phase 12n. 12m says how
an item runs and when a component has reached its goal; it holds here unchanged. The
Raspberry Pi 3B's components are in [phase 25](phase-25-pi-3b-emulated.md).

**Reached when** every component below meets 12l's rubric, or the lead closed its item with
the reason; and every board has its generated page, which `ci.sh deps` refuses when it is
stale.

## Items

### Batch 9, platform, the machine (from phase 12m)

- [x] machine (guide): (done: plan/done/phase-21-bus-and-chip-apis.md)
      - [ ] No driver in `hal/` uses `transfers`: each has a ring and its own record of
        what is in flight. It has run against models only.
- [x] regs (guide): (done: plan/done/phase-21-bus-and-chip-apis.md)
      - [ ] The drivers use the older form, fields that are types, and `modify` with
        `value<R>&`. Both forms are kept until they are converted; new drivers use values.
- [x] devicetree (guide): (done: plan/done/phase-21-bus-and-chip-apis.md)
      - [x] `tree.usable_memory(also)`, or the reason why there is no answer.
        - [ ] No image starts by the new calls yet: they are tested on the trees of QEMU's
          machines and on built ones, not on a real board's.
- [x] acpi (guide): (done: plan/done/phase-21-bus-and-chip-apis.md)
      - [x] `pc.interrupt_input(4)`, for a legacy interrupt.
        - [ ] No image uses the new calls yet: they are tested on the tables of one QEMU
          machine and on built ones, and `search` has not run on a machine with a BIOS.
- [x] pci (guide): graded shippable (2026-12-24): (done: plan/done/phase-21-bus-and-chip-apis.md)
      - [x] `pci::reset_below(port, storage, now, sleep)`, also where the firmware gave
        the addresses. The table of MSI-X is not saved: the driver sends its interrupts
        again, and the result counts who has to.
        - [ ] `reset_below` has run on the simulated space only: no QEMU machine and no
          real card has been reset by it, and no driver in `hal/` calls it.
        - [ ] It does not restore extended capabilities (AER masks, latency tolerance).
      - [x] `pci::enumerate(access, first_bus, visit)`.
        - [ ] `host::all` begins at bus 0; no platform here has another.
- [x] topology (guide): (done: plan/done/phase-21-bus-and-chip-apis.md)
      - [x] `topology-linux` answers for a container's limit on time, `cpu_time()`, and for
        the node of a network card, `node_of_interface("eth0")`.
        - [ ] Both are tested on files in the kernel's shape only, not in a container that
          has a limit, nor on a machine with two nodes.
      - [ ] `examples/multicore-http/main.cpp` still goes through its sets with loops up to
        `max_cpus`, and does not ask for a limit on time.
- [ ] The AArch64 platforms ask `devicetree` for memory, processors and console (decision
      0250, items 14 to 18) in place of their own loops, which differ: `aarch64-kernel` uses
      a memory node that is marked disabled, and `aarch64-uefi`'s `processor_ids` starts a
      processor twice if the tree lists it twice. Read from the code; no machine with such a
      tree is known. After batch 9, with its own check on QEMU. `rtc_seconds` reads a clock
      that the firmware marks disabled, on purpose: it needs `dt::every`.
- [ ] `topology` knows at most 256 processors, a number fixed when it is compiled; more are
      counted and left out, so a larger server uses a part of itself. `plan/rules.md`
      ("Between embedded and general purpose") wants a size that depends on the machine to
      be a run-time value. Not in batch 9 (decision 0250, "Not now"): `cpu_set` is a value
      with its bits inside, and a `machine` holds its lists inside, so both need memory from
      somewhere, also in a kernel that has no heap yet. `topology-linux` and
      `examples/multicore-http/` use both.

### Batch 10, platform, the buses (from phase 12m)

*1 done: [in full](done/phase-21-bus-and-chip-apis.md).*

- [x] serial-bus (guide): (done: plan/done/phase-21-bus-and-chip-apis.md)
      - [ ] `sb::spi_device flash(bus, {.chip_select = 0, .max_hz = 1'000'000});` breaks
            2: without `max_hz` it compiles, and is refused when it runs. Wanted a
            compiler error, as in `spi` below.
- [x] Shared: the same lines on a Pico 2, and a stuck wire on a Pi 3 (decision 0243, items 13 to 15)... (done: plan/done/phase-21-bus-and-chip-apis.md)
      - [ ] There is no `rp2350::board`, as 0246's `raspberry-pi` has for a Pi. A person
            with both boards meets these differences: 1. a Pico 2 program begins with some
            25 lines of addresses, reset bits and clocks; 2. a start that fails is `false`
            or an error there, and an exception on a Pi; 3. nothing says that the image is
            on the wrong board; 4. a loop polls at full speed there, and has no named
            interrupts to sleep for; 5. a transaction on a bus holds the core, 0.12 ms for
            a register at 400 kHz; 6. a Pi's `gpio_bank` needs a flag for pins that can be
            waited for, and the Pico's never does.
            - [x] `pico2::computer` (`hal/pico2`, decision 0276): one object that is given
                  the list of what a program uses, with outputs, the timer and the sleep,
                  and a simulated Pico 2 (`pico2_computer_test`).
            - [x] The start-up and the file for the board (`platforms/rp2350-pico2`,
                  `vtr_pico2_image`): `pico2_blink.uf2`, and the start-up on QEMU's
                  `mps2-an505` (`pico2_start_ok_qemu`). Nothing has run on a board.
            - [x] Inputs, I2C and text on a serial port as parts of the list
                  (`pico2_wires_test`), and the lamp of `ti`'s guide as a whole program,
                  `pico2_heat_lamp` (`ti_lamp_pico2_test`). Not on a board.
            - [x] PWM and the watchdog as parts of the list (`pico2_pwm_test`), and the
                  fan of `pwm`'s guide as a whole program, `pico2_cooler`
                  (`pwm_pico2_test`). Not on a board.
            - [x] Sound as a part of the list, pico::i2s_out<20, 18> (decision 0278): (done: plan/done/phase-21-bus-and-chip-apis.md)
                  - [ ] Whether a DMA channel started after an abort counts a FIFO's
                        requests anew, and whether its READ_ADDR counts what has arrived,
                        only the chip can say. If not, samples are lost or heard twice
                        after a cancel, and the driver tells it (`rp2350_i2s_test`).
                  - [ ] Sound in, from a microphone with I2S: the PIO has no program for
                    it.
                  - [ ] A second `i2s_out` in one list, on PIO1. Nobody has asked for it.
            - [ ] The GPSDO HAT's start-up leaves an earlier program's DMA, second core
                  and pins running after a debugger's restart.
                  `rp2350::end_earlier_program`, which the Pico 2's start-up calls, is
                  written for both.
            - [x] `sim_space::add` of `regs` panics when its slots are full (`regs_test`): a
                  model can no longer lack a register without a word. No model in the tree
                  did.
            - [x] rp2350::clocks is made from the chip, clocks(mapped_chip{}), which finds the six blocks itself. (done: plan/done/phase-21-bus-and-chip-apis.md)
            - [x] The ADC, SPI and the chip's own temperature sensor as parts of the list: (done: plan/done/phase-21-bus-and-chip-apis.md)
                  - [ ] An SD card on SPI is not supported. It would take the SPI mode in
                        `sd` (its own commands and answers, CRC7 for the commands before
                        CRC is off, tokens around a block); a select that stays low over
                        several transactions, or transactions of 512 bytes and more, where
                        `spi` has 64; ones on MOSI while the program reads, where the
                        driver sends zeros (the byte to send belongs in `serial-bus`'s
                        interface); and 74 clocks with the select high before the first
                        command.
                  - [ ] On the first board: how far the chip's temperature and a known
                        voltage are off, and how long the first reading after `start()`
                        is wrong. The header of `hal/rp2350`'s converter lists what the
                        datasheet leaves open.
            - [x] Text over the USB cable that powers the board (decision 0280): (done: plan/done/phase-21-bus-and-chip-apis.md)
                  - [ ] First: a judge that is not ours, Linux's own USB host. No real
                        computer has met this device, and every check so far comes from our
                        own reading of the specifications. A program on 127.0.0.1 has the
                        device behind it (`usb_device::device` with `serial` over
                        `plain_controller`, then over the RP2350's driver on its model),
                        moved by a script on `testing/running_host.hpp`, and speaks the
                        USB/IP protocol of the kernel's `Documentation/usb/usbip_protocol.rst`:
                        each URB that comes becomes a control transfer or the INs and OUTs
                        of an endpoint. Then `cdc_acm` binds and `/dev/ttyACM*` is opened,
                        closed and read by `cat`, `screen` and a program without DTR.
                        - A small helper needs root: it loads `vhci_hcd` and `cdc_acm`, and
                          hands the connected socket to `vhci_hcd` by writing port, socket,
                          device id and speed (full) to its `attach` file in sysfs. It was
                          not tried: check the format and that the socket is the writer's
                          own. All else runs as a user in the group of the port.
                        - Skipped without the module, and started by hand by the lead,
                          never by a test: it adds a device to the computer that runs it.
                          Never with a real USB device.
                        - Linux's timing over a socket is not a cable's: what depends on
                          microseconds stays with the model's sweeps.
                        - What it answers: whether text of a closed port is kept, the echo
                          before a terminal switches it off, `-hupcl`, the empty packet
                          that says who reads, a program that comes back within a second.
                  - [x] Second: what somebody types, text.read_line() and text.read() (usb_device::typing, decision 0280... (done: plan/done/phase-21-bus-and-chip-apis.md)
                        - [ ] An echo that another program switches on in an open port
                              without an opening is noticed after up to about a hundred of
                              the board's own lines, and one that adds no CR and takes
                              over 30 ms never. Neither was seen on a real computer.
                        - [ ] The other uses of the port, a file or a protocol of bytes,
                              and typing on the serial wire of `text`: not built.
                        - [ ] `usb-device`'s guide has no example of `typing` for who
                              writes the part of another board.
                  - [ ] On the first board: the six questions in the README of
                        `platforms/rp2350-pico2`, "To try on the first board".
                  - [ ] The board does not see whether a cable is in (a Pico 2 has a pin
                        for it), draws what it draws while the computer sleeps, has no
                        serial number, and cannot be sent to its boot loader over USB.
                  - [ ] `usb_device_bench`'s numbers are older than the library's last
                        changes: taken again in the next quiet window.
                  - [ ] Other functions than text: CDC-ECM (a board that is a network
                        adapter), mass storage, HID; and DWC2's device mode, for a
                        Raspberry Pi Zero 2 W, under the same `usb-device`.
      - [ ] The pin banks of `bcm2835` and `rp1` have no test for a wait for low that begins
            while a wait for high ends. The one of `rp2350` lacked it too, and a mutant
            survived there.
      - [ ] 63 of the entries in `hal/rp2350/tests/mutations.json` were not run since they
            were moved; three of the 31 that were run had proved nothing before.
- [x] i2c (guide): a register is read in one line, co_await i2c::read_register<2>(chip, 0x00), and... (done: plan/done/phase-21-bus-and-chip-apis.md)
      - [ ] `vtr::paged_buffer_pool<> buffers(16); // before the bus, which writes to them`
            breaks 5: wanted the wrong order refused by the compiler.
      - [ ] `{.core_hz = core_hz, .restart_may_become_stop_start = true};` breaks 3:
            wanted the field in the chip's own configuration, not for the whole bus.
      - [ ] `read_register` costs 174 instructions more than the same `transfer` (943 to
            1117, Clang 20; 1600 to 1929, GCC 14: `i2c_bench` under `tools/perf/insn.py`).
            The transfer itself takes 0.12 ms at 400 kHz, and the guide says so.
- [x] spi (guide): a command and its answer are one line, co_await spi::command<3>(flash, 0x9f), and a... (done: plan/done/phase-21-bus-and-chip-apis.md)
      - [ ] A display's command with a picture behind it, larger than one buffer: "a chip
            select held across transactions" breaks 4: wanted `chip.hold()`.
      - [ ] `auto converter = spi::chip_at(bus, buffers, {.chip_select = 0, .max_hz = 1'000'000});`
            breaks 2: wanted a compiler error for a missing `max_hz`.
      - [ ] A command of several bytes, as a flash chip's reading wants: only `transfer`
            sends one. Wanted `spi::command<64>(flash, std::array{...})`.
      - [ ] `vtr::paged_buffer_pool<> buffers(16); // before the bus, which writes to them`
            breaks 5, as in `i2c` above.
- [x] i2s (guide): a sound is a function of frames, co_await i2s::play(port, memory, fill) with frame... (done: plan/done/phase-21-bus-and-chip-apis.md)
      - [ ] `pi::pcm_controller controller(registers(0x3f20'3000), clocks, clock);` breaks 1:
            the addresses of the chip's blocks. Wanted: a board that knows its own.
      - [ ] `say(describe(vtr::exec::run(play_a440(*port, memory, gaps), controller)));`
            breaks 4: the Pi's controller has to be served about every millisecond. Wanted:
            one that takes the samples from memory by itself (DMA).
      - [ ] A second sound on a port that went on has `after_gap()` once although no call
            was late: it tells of the pause before it. `port.stop()` in the function's
            first call stops nothing, and later on the port starts again for the block in
            hand. Both are said in `stream.hpp`; a port that tells whether it runs would
            settle them.
      - [ ] On the BCM2835's register model, with halves of 16 frames and a clock that
            goes away, a player that begins again at once is ended once more with
            `stopped` by the recording's failure, which comes later in the same pass. Not
            seen with halves of 480 frames.
- [x] gpio (guide): (done: plan/done/phase-21-bus-and-chip-apis.md)
      - [ ] `pi::gpio_bank<registers, true> pins(registers(0x3f20'0000)); // true: with edges`
            breaks 1: a bare `true`. Wanted: a bank whose pins have edges when a program
            waits for one, as `rp2350`'s do.
- [x] pwm (guide): a waveform is said as people say it, pwm::pulse(milliseconds(20)... (done: plan/done/phase-21-bus-and-chip-apis.md)
      - [ ] `pi::pwm_block timer(registers(0x3f20'c000), clocks, clock);` breaks 1: the
            addresses of the chip's blocks. Wanted: a board that knows its own.
- [x] adc (guide): a reading is in volts, co_await adc::read_volts(input), and so is a series... (done: plan/done/phase-21-bus-and-chip-apis.md)
      - [ ] `adc::samples<100> memory; // before the converter, which writes to it` breaks
            5, as in `i2c` above.
      - [ ] What is in front of the pin is undone at each use. Wanted
            `adc::read_volts(input, adc::divided_by(2))`.

### Batch 14, CPUs and SoCs (from phase 12m)

*1 done: [in full](done/phase-21-bus-and-chip-apis.md).*

- [ ] `aarch64` ([guide](../hal/aarch64/USAGE.md)): a coroutine run on a bare board by one
      call, and a crash that names its line.
      Target example: examples/aarch64_target.cpp (new): the greenhouse in ten lines, whose
      report says `watch` and the line of the bug.
      - `vtr::exec::executor executor{vtr::time::clock_ref(clock)};` breaks 1: wanted
        `vtr::platform::run(watch(sensor));`, the same on every platform.
      - `const unsigned long long alarms = a64::interrupts_taken().timer - before;` breaks
        1: wanted a `print` that knows its arguments, as `log` does.
      - "GICv3 and the ITS" breaks 4: wanted a driver for it, for cloud servers.
      - `a64::print("%d degrees\n", sensor->celsius); // the bug: is there a thermometer?`
        breaks 4: a panic or a fault ends in `platform::finish(1)`, which turns the board
        off (`platforms/aarch64-kernel/src/board.cpp`), so nothing unattended comes back.
        Wanted: a program can choose `platform::reset()`, on every platform that has it.
        Design (Claude's, 2026-12-24; nothing is built):
        - One name, `vtr::platform::after_crash()`, `[[noreturn]]` and `noexcept`. It is
          what `vtr_panic_handler` (`platforms/uefi-common/src/runtime.cpp` and
          `trace.cpp` beside it) calls in place of `finish(1)`. The platform's own is a
          weak symbol that calls `finish(1)`, so a program that says nothing keeps today's
          end, at the cost of one jump.
        - A program chooses by defining it: `reset()`, then `finish(1)` in case the reset
          does not come. That is a choice at link time, so no flag is read in a crash.
        - A normal end (`app_main` returns) stays `finish(status)`: only a panic or a fault
          restarts. An image under test keeps the default, or QEMU would boot for ever.
        - A crash at every start restarts for ever. A pause before the reset (5 s, the
          clock read with interrupts off) keeps the report readable and the power supply
          calm. A count of restarts needs memory that survives a reset, which no platform
          here promises: left out, and said in the guide.
        - The report must be out before the reset. `finish` waits for nothing after its last
          line, and a reset would cut what is still in the serial port's FIFO: the pause
          covers it.
        - Platforms without `reset()` get it first, or refuse the definition at link time.
        - Tests: on `virt`, an image that panics once and is seen to boot twice (QEMU
          without `-no-reboot`, ended by the test after the second banner); on `raspi3b`
          the same through the PM block; and the size of an image that does not choose.
        - Set aside: a watchdog left running through `finish` (it needs a watchdog, and
          hides a crash as a hang); a run-time setting (state that a crash may have
          overwritten).
      - `bool bind_scanner() { return a64::bind_spi(interrupt, line, /*edge=*/false); }`
        (`arm`'s guide) breaks 2: a binding cannot be undone, and a second one of the same
        interrupt gives false, so a function that opens a device works once. Wanted: a
        binding that ends with its owner.
      - `a64::set_interrupt_sink(nullptr); // on every way out: `raised` ends here` (`arm`'s
        guide) breaks 2: whoever forgets it leaves a pointer to a dead object, and the next
        interrupt writes through it. Wanted: a sink that takes itself out, or `run` that
        sets it and takes it out; on `x86_64`, `cortex_m` and `riscv` as well.
      - Held by the release check: `tests/crypto_features_test.cpp`,
        `tests/drivers_test.cpp`.
      - Holds 2: in this guide's own programs, whose crash says the function and its line;
        the two calls of `arm`'s guide above are open.
      - Holds 3: another serial port, another interrupt controller and more cores are
        fields or one call.
      - Holds 5: no example reaches inside the library or works around a defect.
  - [x] A crash names its function and its line through `tools/symbolize/symbolize.py`,
        and its callers (decision 0257 item 15; `kernel_guides_virt_qemu`).
- [ ] `x86_64` ([guide](../hal/x86_64/USAGE.md)): a coroutine run on a bare PC by one call.
      Target example: examples/x86_64_target.cpp (new): the strobe light in ten lines.
      - `vtr::exec::executor executor{vtr::time::clock_ref(clock)};` breaks 1: wanted
        `vtr::platform::run(flash());`, as for `aarch64`.
      - `const long long late = (executor.now() - due).ns;` breaks 1: wanted a `print` that
        knows a duration.
      - "CPU hot-plug, a core stopping" breaks 4: wanted a core that can be stopped and
        started again.
      - Held by the release check: `tests/console_test.cpp`,
        `tests/crypto_features_test.cpp`, `tests/entropy_test.cpp`,
        `tests/tsc_math_test.cpp`.
      - Holds 2: a mistake of the four kinds is named, and a processor that lacks a part
        is refused by the part's name.
      - Holds 3: the timer is a type that the caller chooses; `hyperv` brings another.
      - Holds 5: no example reaches inside the library or works around a defect.
- [ ] `cortex_m` ([guide](../hal/cortex_m/USAGE.md)): a chip that can be bought.
      Target example: examples/cortex_m_target.cpp (new): the door alarm with a clock that
      the board brings, SysTick for one.
      - `cm::timer_clock clock;` breaks 3: wanted `setup` over a clock and a serial port of
        the board's, as `aarch64` takes a serial port in two functions.
      - `cm::set_interrupt_sink(&interrupts);` breaks 2: wanted that `run` sets it, or a
        panic at the first interrupt without one.
      - `cm::enable_line(meter_line); // the handler shut it` breaks 2: wanted that the next
        `wait` on the line opens it, on every machine (`riscv`'s `enable_line`, `aarch64`'s
        `rearm_spi`), so that nobody can forget it.
      - `constexpr unsigned meter_line = 0;` breaks 4: wanted `route_device_lines`, as
        `platforms/riscv32-virt` has it; the lines are one range of eight inputs.
      - [x] A device that held its line re-entered the handler for ever, and no coroutine ran to serve it (a... (done: plan/done/phase-21-bus-and-chip-apis.md)
      - `vtr::exec::run(executor, house(executor, interrupts), idle, interrupts);` breaks 1:
        wanted `vtr::platform::run(house());`, as for `aarch64`.
      - "TrustZone partitioning (SAU, IDAU) and the MPU" breaks 4: wanted the MPU over
        address 0 and the program's code: a read through a null pointer gives a number
        today, and a write changes the program (seen in QEMU, 2026-12-24).
      - Held by the release check: `tests/drivers_test.cpp`.
      - Holds 5: no example reaches inside the library or works around a defect; the water
        meter's hook, which did, is gone.
- [ ] `riscv` ([guide](../hal/riscv/USAGE.md)): the RP2350's cores, and a fault by its
      function's name.
      Target example: examples/riscv_target.cpp (new): the robot's report says `paint`.
      - "Naming the place of a fault" breaks 2: wanted `tools/symbolize/symbolize.py` to
        read `mepc`, as for `aarch64`.
      - "The RP2350's external interrupt controller, Xh3irq" breaks 4: wanted its driver
        (phase 13f has it).
      - "Interrupt nesting and priorities" breaks 4: wanted the PLIC's priorities, which
        the driver sets all alike.
      - `vtr::exec::executor executor{vtr::time::clock_ref(clock)};` breaks 1: wanted
        `vtr::platform::run(dry());`, as for `aarch64`.
      - Held by the release check: `tests/drivers_test.cpp`, `vtr/riscv/plic.hpp config`.
      - Holds 3: a serial port and an interrupt controller of the board's go in by one
        macro and one function.
      - Holds 5: no example reaches inside the library or works around a defect.
- [ ] `arm` ([guide](../hal/arm/USAGE.md)): a serial port that brings its own interrupt,
      and says where a character was lost.
      Target example: examples/arm_target.cpp (new): the till on `virt` with a port that is
      given its interrupt line and served by the run loop, in half the lines.
      - `port.set_kick([](void*) noexcept { a64::self_interrupt(line); }, nullptr);` breaks
        2: wanted an argument of the constructor.
      - `while (co_await raised.wait(line, stop))` breaks 1: wanted a port that is served
        without a coroutine of the program's own.
      - [x] scanner = port.connect(); over an open stream gives an open one, where the move assignment... (done: plan/done/phase-21-bus-and-chip-apis.md)
      - `if (!got.status || *got.status == 0)` breaks 2: wanted the bytes before the loss,
        then a value for it.
      - "Modem lines (RTS/CTS flow control, DTR, DSR, DCD, RI)" breaks 4: wanted RTS and CTS.
      - "parity and two stop bits" breaks 4: wanted them as fields of `open`.
      - Holds 3: the registers, the clock and the device that moves the bytes are types that
        the caller gives.
      - Holds 5: no example reaches inside the library or works around a defect.
- [ ] `rp1` ([guide](../hal/rp1/USAGE.md)): the pins of a Pi 5 from one call.
      Target example: examples/rp1_target.cpp (new): the quiz, whose `main` opens the chip
      in one line and prints the reason when it cannot.
      - `if (!found || !chip.start(bench.dev, *found, bench.rp1.windows()))` breaks 1:
        wanted `rp1::open(device, bridge, map)`, which gives a started chip or throws why
        not, with the pins as `chip.pins()`.
      - `rp1_tests::gpio_model wires(bench.rp1);` breaks 3: wanted `gpio_model.hpp`, and
        `fixture.hpp`'s bus with one chip on it, in `testing/`.
      - "QEMU has no Pi 5" breaks 4: wanted a start-up for the board (phase 15g).
      - [x] A lost chip is told: the poll that finds it ends the waits with `fault`, a pin's
        `level()` gives `fault`, and `gpio_bank::present()` asks an idle bank.
      - `lamp->write(false); // goes nowhere, and says nothing` breaks 2: `read()` is true
        when the link is lost, as an open button is, and generic code over `digital_input`
        and `digital_output` cannot ask. Wanted: the concepts of `gpio` have a form that can
        say `fault`, on every bank that sits behind a bus.
      - Holds 5: no example reaches inside the library or works around a defect.
- [ ] `pico2` ([guide](../hal/pico2/USAGE.md)): a program that can be asked something.
      Target example: examples/pico2_target.cpp (new): the lamp is switched by what
      somebody types into the terminal.
      - `auto [lamp, text] = computer.start(); // in the order of the list` breaks 2:
        wanted names that come from the list.
      - "What somebody types into the terminal: it is thrown away" breaks 4: wanted
        `co_await text.read_line(room)`.
      - "It has not run on a board yet" breaks 4: wanted a run on a board, with each of
        the three systems.
      - Holds 1: a list, `start()` and `run()`; nothing is copied without a meaning.
      - Holds 3: the serial wire, a number of one's own and the simulated board are a word
        away.
      - Holds 5: no example reaches into `detail/`.
- [ ] `usb-device` ([guide](../libraries/platform/usb-device/USAGE.md)): a board that is
      more than a port that talks.
      Target example: examples/usb_device_target.cpp (new): a device that answers what is
      typed, and one that is a network adapter.
      - "Text from the computer: what it sends is taken and thrown away" breaks 4: wanted
        `text.read()`.
      - "Network adapters (CDC-ECM), disks and keyboards: no function here does them yet"
        breaks 4: wanted a board that is a network adapter.
      - Holds 1: an identity, a controller and a function, and three calls.
      - Holds 2: the names are the reader's: a cable, a computer, text.
      - Holds 3: another controller or function is another type.
      - Holds 5: no example reaches into `detail/`.
- [ ] `rp2350` ([guide](../hal/rp2350/USAGE.md)): a signal of one's own in one step.
      Target example: examples/rp2350_target.cpp (new): the lights of the tank, whose
      `start` names the program, the pin and the time of a step, once each.
      - `block_.exec(0, pio::ins_set_pindirs_1); // the pin is an output` breaks 1: wanted
        `configure` to set the direction of the pins in `out_base` and `set_base`, and to
        take a `gpio` that it hands them over from.
      - `.clkdiv_int = 15, // 150 MHz / 15: a step is 0.1 us` breaks 3: it is right for
        one clock only. Wanted: the time of a step, with the divider from the running
        `clock_plan`.
      - [x] The models are in `vtr/rp2350/testing/`, for a program's own tests.
      - "every block is tested against a model written" breaks 4: wanted a start-up for a
        Pico 2, with the image definition that `platforms/rp2350-gpsdo-hat` has, and a run
        (phase 15b).
      - Held by the release check: `vtr/rp2350/clocks.hpp pll_config`,
        `vtr/rp2350/dma.hpp dma_config`, `vtr/rp2350/gpio.hpp pad_config`,
        `vtr/rp2350/pio.hpp sm_config`, `tests/clocks_test.cpp`, `tests/dma_test.cpp`,
        `tests/i2c_test.cpp`, `tests/pio_test.cpp`, `tests/spi_test.cpp`,
        `tests/target_probe.cpp`, `tests/timer_gpio_test.cpp`, `tests/uart_test.cpp`.
      - Holds 2: a wrong program does not compile, and a full place or a running helper is
        an error with a name.
      - Holds 5: no example reaches inside the library or works around a defect.
- [ ] `barrier` ([guide](../hal/barrier/USAGE.md)): a missing barrier that a test finds.
      Target example: examples/barrier_target.cpp (new): the same ring, whose test fails
      when any one of the three barriers is taken out.
      - "A missing `dma_rmb` is caught by no test" breaks 2: wanted a model of a device that
        sees loads as well as stores, or a checker of the compiled driver.
      - Holds 1: each barrier is one call without arguments.
      - Holds 3: there is nothing to replace; each processor has its own instruction.
      - Holds 4: the three are all that the nine DMA drivers here use.
      - Holds 5: no example reaches inside the library or works around a defect.
- [ ] `sifive` ([guide](../hal/sifive/USAGE.md)): a transfer that wakes the processor.
      Target example: examples/sifive_target.cpp (new): the flash chip's name read by
      `run`, with the processor asleep between the bytes.
      - "Nothing wakes a sleeping core" breaks 2: wanted the block's interrupt, or a
        `next_due()` that is due at once while frames are on their way. Today a plain idle
        source makes a transfer of up to 8 bytes last to its bound, 2 ms, and a longer one
        `timeout`: read in `spi.hpp` (`next_due`, `step`), and shown by no test.
      - `auto flash = controller.attach({.chip_select = 0, .max_hz = 50'000'000});` breaks
        2: wanted `chip_selects` without a default. It is 1, and a newcomer's program for a
        device on chip select 1 compiled and was refused.
      - "two and four data lines" breaks 4: wanted four, with `spi-nor`'s quad reads.
      - Holds 1: the block is a type, two numbers and a flag.
      - Holds 3: the registers and the clock are types that the caller gives.
      - Holds 5: no example reaches inside the library or works around a defect.

### Batch 15, device drivers (from phase 12m)

Decision 0246 has the design for `e1000`, `nvme`, `xhci`, `dwc2`, `sdhci` and
`lan95xx`, the order of the steps, and which of the wishes below were wrong.

- [ ] `designware` ([guide](../hal/designware/USAGE.md)): a block that the chip's library
      hands out ready, and a bus that serves itself.
      Target example: examples/designware_target.cpp (new): the freezer on a Pico 2, with
      the bus served by a task beside another one.
      - `{.clock_hz = clock_hz, .fifo_depth = 16}, wires);` breaks 1: wanted `rp2350` to
        hand out the block with its clock, its depth, its pins and its reset, as
        `rp1::i2c_block` does in part. 13f has the port of `rp2350`'s own `i2c_master` onto
        this driver, which is the place.
      - `while (!now.has_value())` breaks 3: wanted one task that serves any bus driver: it
        waits for the interrupt or `next_due()`, then calls `poll()`. Every driver of
        decision 0088 has this loop, and each program writes it.
      - `std::puts(done.status.error() == spi::error::unsupported ? "  too long for this select"`
        breaks 2: wanted an error that says too long, and the longest length from the device.
      - "no public register list" breaks 4: wanted a run of the sound and DMA blocks on a
        board (phase 15).
      - Holds 5: no example reaches inside the library or works around a defect.
      - [x] `start()` could only fail on the RP2040 and RP2350, whose IC_COMP_PARAM_1 reads
            0: `fifo_depth` in the configuration says what the block does not
            (`designware_i2c_test`).
- [ ] `sciosense` ([guide](../hal/sciosense/USAGE.md)): the time between two edges as a
      number, and a chip that says whether it is still there.
      Target example: the rangefinder and the gauge, with no arithmetic on periods.
      - `return periods * 100'000 + to.stop - from.stop;` breaks 1: wanted
        `tdc.picoseconds(from, to)`.
      - `controller, {.chip_select = 0, .mode = as6500::spi_mode_required, .max_hz = 20'000'000});`
        breaks 1: wanted `as6500::tdc tdc(controller, 0, clock);`.
      - [x] A converter says whether it still has its settings: `tdc.check()` reads them
            back, and gives `restarted` when they are gone (decision 0243, item 12;
            `sciosense_test`, `examples/sciosense_faults.cpp`).
      - [x] A data line that is held low is `wrong_id` from `drain`, and gives no edge.
            Before, each `drain` gave 68 edges at period 0.
      - [x] The GPSDO HAT's firmware calls `check()` for a converter that gave no result in
            a whole second, and starts one that lost its settings again
            (`gpsdo_hat_twin_test`). It stayed silent until the image started again.
      - Holds 2: what the driver can see of a missing, restarted or held chip is an error
        with a text.
      - Held by the release check: `vtr/sciosense/as6500.hpp config`.
      - Holds 3: the bus and the delay are types that the caller gives, so `distance` runs
        on the model and on a board.
      - Holds 4: every setting of the four inputs, the queues and the clock has a name, and
        `gpsdo` goes on where a time scale is needed.
      - Holds 5: no example reaches inside the library or works around a defect.
- [ ] `skyworks` ([guide](../hal/skyworks/USAGE.md)): a plan taken from the export as it is,
      and a chip that keeps itself running.
      Target example: examples/skyworks_target.cpp (new): the chip started from an export's
      text, polled from a loop, trimmed and slid in a line each.
      - `auto output = si534x::dco<decltype(chip)>::open(chip, 0, 20e-6);` breaks 1: wanted
        `chip.dco(0, 20e-6)`.
      - `return moving.transform([](double) {});` breaks 1: wanted
        `output->offset()` for what was set, and no result to drop.
      - "the program holds the plan as a list of registers" breaks 4: wanted
        `chip.bring_up(si534x::clockbuilder(text))`.
      - `then(step::load, now_ms + 400); // the chip needs 300 ms from the end of the preamble`
        breaks 4: wanted `chip.poll(now)`, which also sees a supply that failed between two
        steps (the preamble's registers read back before the plan).
      - `const double step = seconds > 0 ? 1e-7 : -1e-7;` breaks 4: wanted
        `output->slide(25e-9)`.
      - Holds 2: a chip that lost its power is an error of the next step.
      - Holds 3: the bus and the delay are types that the caller gives, and the same steps
        run at once or from a loop.
      - Holds 5: no half-written divider is made active, whatever the bus does.
  - [x] A chip that lost its power is noticed by the next DCO step, which gives restarted and writes no... (done: plan/done/phase-21-bus-and-chip-apis.md)
- [ ] `ti` ([guide](../hal/ti/USAGE.md)): a DAC that takes volts.
      Target example: examples/ti_target.cpp (new): the thermometer and the voltage, with
      the bench from public headers.
      - [x] Its two models are in `vtr/ti/testing/`, for a program's own tests.
      - `std::round(volts / reference * 65536)` breaks 4: wanted `dac.write_volts(3.3)`.
      - `{.chip_select = 0, .mode = dac8830::spi_mode_required, .max_hz = dac8830::max_hz}`
        breaks 1: wanted `dac8830::dac dac(controller, 0);`.
      - Holds 2: the calls (probe, measure, write) say what they do, and each error has a
        text for a person.
      - Holds 3: the bus and the delay are types that the caller gives, so the same
        program runs on the model and on a board.
      - Holds 5: no example goes around a defect, and the models are public.
- [ ] `e1000` ([guide](../hal/e1000/USAGE.md)): a card that starts in one call, and a
      cable that a program can wait for.
      Target example: examples/e1000_target.cpp (new): the socket tester on a PC and on
      the model, on public headers.
      - [x] `describe(started.error())` says why the card does not start, the model is
            `<vtr/e1000/testing/sim_nic.hpp>` for a program's own tests, and `nic_config`
            has `valid()` for its rings (the vectors depend on the chip: `init` checks them).
      - [x] e1000::card starts with one call, takes its memory itself, sleeps between interrupts and notices... (done: plan/done/phase-21-bus-and-chip-apis.md)
      - [x] `co_await io::link_change(card, time, stop)` waits for the cable, for every
            packet device with `link_changed()` (`async_io_test`, `e1000_card_test`).
      - A frame that the card drops because no buffer waits is counted by the card and
        read by nobody: wanted it in `nic_stats`.
      - Holds 3: the same `check_socket` runs on the model and on both chips.
      - Holds 4: the same program sleeps until a frame comes, copies none, and names one
        chip, so its image has the code of one.
- [ ] `nvme` ([guide](../hal/nvme/USAGE.md)): a drive that starts in one call, has a time
      limit, and lets the processor sleep.
      Target example: examples/nvme_target.cpp (new): the report on each drive of a PC and
      the loading of a picture, without the guard, on public headers.
      - [x] `describe(started.error())` says why the drive does not start, the model is
            `<vtr/nvme/testing/sim_controller.hpp>` for a program's own tests, and `config`
            has `valid()`.
      - [x] `nvme::drive` starts with one call on a machine's `pci::host`, and takes its
            memory itself (decision 0246, item 5; `nvme_drive_test`, `guides_nvme_qemu`).
      - `vtr::lease blocks = vtr::lease::borrow(bytes); // room for bytes, none in it yet`
        breaks 1: a reader's first write failed for want of the `commit` after it. Wanted
        `write_blocks(place, bytes, block_write::fua)` on a span, for every block device.
      - [x] Each request to `nvme::drive` has a limit, `{.time_limit = seconds(30)}`, after
            which every request ends and the drive is switched off.
      - [x] `virtio`'s disk has such a limit too, as a type of its own,
            `virtio::timed_disk`, and its guide needs no guard (`virtio_timed_disk_test`).
      - [x] `nvme::drive` waits for as long as the controller reports (CAP.TO), and lets the
            rest of the program run meanwhile. `init` still counts register reads.
      - [x] The completions of `nvme::drive` come by MSI-X or MSI, `{.interrupt = line}`.
      - `using driver = nvme::legacy::device<drive, nvme::testing::host_dma>;` breaks 4:
        gone when `fat` takes a converted device (13j's E9).
      - `co_await vtr::when_all(load_pieces(disk, job), load_pieces(disk, job), load_pieces(disk, job),`
        breaks 1: wanted `block::load(disk, first, into)`, for every block device.
      - Holds 3: the same functions run on the model and on a PC.
- [ ] `cadence` ([guide](../hal/cadence/USAGE.md)): a network card that sets its own speed,
      and a serial port that a program can wait for.
      Target example: examples/cadence_target.cpp (new): the list of a network's machines
      on the model and on a board, on public headers.
      - `using memory = vtr::aarch64::identity_dma; // the controller sees the processor's caches`
        breaks 4: wanted the GEM over `noncoherent_dma`, as the Pi's drivers have it.
      - `card.set_link(*link); // the controller has to send at that speed` breaks 1:
        wanted `co_await card.link_up(stop)`, the shared wait of `e1000`'s item
        (`io::link_change`, which the GEM does not fit: its cable is `phy`'s), with the
        transmit clock.
      - [x] The example for a board sleeps between interrupts, by `exec::on_line`
            (`kernel_guides_cadence_qemu`).
      - [x] exec::on_line takes a gem_device as it is: (done: plan/done/phase-21-bus-and-chip-apis.md)
      - [ ] `exec::on_line` refuses, when it compiles, a device whose `acknowledge()` it
            cannot use. And one `run` for the takers of `usb::sockets` and a network,
            which a program now starts one by one.
      - [x] `describe(started.error())` says why the controller does not start, the model is
            `<vtr/cadence/testing/sim_gem.hpp>` for a program's own tests, and `gem_config`
            has `valid()`.
      - [x] co_await port.read_line(room), for every serial port: (done: plan/done/phase-21-bus-and-chip-apis.md)
        - [x] co_await port.write("S\r\n") does not hold the loop, and ask() gives the line that answers, over... (done: plan/done/phase-21-bus-and-chip-apis.md)
          - [ ] A device that sends something behind each line's end (an ETX, a prompt)
                and then pauses gives `read_line()` one line and none after it. Wanted a
                field of `line_rules` that names the character; a guess would take the
                rest of a cut line for a line.
          - [ ] A device that says "wait" (XON and XOFF, RTS and CTS) is not heard.
          - [ ] No image boots `parcel_scale`, and no real UART has sent with it. Wanted
                a test on QEMU's Pi whose peer answers an `S`.
          - [ ] The Pi's header has one port. Wanted a second one, for a scale and a
                label printer at one Pi: a USB serial adapter as a `serial::receiver` and
                `serial::sender`.
        - [ ] A loop that stands still while a cable goes out and comes back in a line
              does not see the pause, and gives a line without its middle.
        - [ ] No real UART has been read with it, and the Cadence one in no image.
      - Holds 3: the same `who_is_here` runs on the model and on QEMU's ZCU102.
- [ ] `xhci` ([guide](../hal/xhci/USAGE.md)): a port that gives its device in one call, and
      a change of a port that a program can wait for.
      Target example: examples/xhci_target.cpp (new): the watch, without its table of
      ports, its pause or its addresses, on public headers.
      - [x] `describe(started.error())` says why the controller does not start, and the
            model is `<vtr/xhci/testing/sim_xhci.hpp>` for a program's own tests.
      - [x] `xhci::controller` starts with one call, sleeps between interrupts, and gives
            its memory back when it is pulled out (decision 0246, item 7;
            `xhci_controller_test`, `kernel_guides_virt_qemu`, `guides_qemu`).
      - [x] Addresses, and a second sink for a hub, are not the program's any more:
            `usb::sockets` has both (items 9 to 11).
      - [x] usb::root_watcher (vtr/usb/root_watch.hpp) watches a controller's root ports, gives out the... (done: plan/done/phase-21-bus-and-chip-apis.md)
      - [x] No example has a `no_sleep` any more: `exec::run` asks each device for its next
            deadline, and those for a machine wait for an interrupt.
      - "Isochronous endpoints, streams, USB 3 hubs" breaks 4: wanted isochronous
        transfers.
- From phase 12g, the theme's lanes under protan vision:
  - [ ] The lanes against the status colours stay remarks under protan vision:
        0.0200 (light, lane 1 and info) and 0.0211 (dark, lane 3 and info),
        below 0.05; `clear_of` at 0.03 or 0.04 does not compile.

### Board pages, the levels (from phase 12n)

Claude's reading of "'tested', 'emulated', 'unfinished', 'unstarted', etc.", ordered from
most to least mature; a row takes the highest level its evidence shows:
- **tested:** run on the physical board and passed, from a recorded run (below). A run
  older than the last change to the component shows as "tested at REV, changed since".
- **emulated:** a ctest case boots this board's image in an emulator of the board (QEMU
  `raspi3b`, `mps2-an505`, `virt`) and exercises the component. A test counts for a row
  only when the manifest names it there (the test's `exercises` list, checked to be a
  registered test of that board's preset); linking the component into a booted image is
  not evidence, so a board's network stack is not emulated because its image boots.
- **modeled:** tested only against a register model or the simulator; no emulated board
  runs it on this board.
- **host-tested:** a library that the image links and that has its own tests, which run on
  the development machine; no test shows it on this board, its emulator or its twin.
  (Claude's reading, 2026-12-23, after the first pages: "modeled" was the wrong word for a
  library that has no model. The owner's list ends in "etc.".)
- **unfinished:** code exists for this board, and no test shows it working; the manifest
  says what code (`here`).
- **unstarted:** no code for this board. A driver that exists and that nothing of the
  board uses yet (`driver`) is named in the row and does not make it "unfinished".
- **not needed:** listed in the board's manifest as deliberately unused, with the reason.

Except for "tested", a level comes from the tests that the build files register, not from
a passing run; the index says so, and that some of them skip on some machines.

### Board pages (from phase 12n)

- [ ] Batch 1, the machinery and the pages:
  - [x] A manifest per board (platforms/support/rpi-3b.json and eleven more): (done: plan/done/phase-21-bus-and-chip-apis.md)
  - [x] Recorded hardware runs, platforms/support/hardware-runs.json: (done: plan/done/phase-21-bus-and-chip-apis.md)
    - [ ] Hyper-V: no recorded run changes an adapter or removes a disk under load.
    - [ ] The other boards. The Pi 3B's tests are those of 13k's check sheet; every other
          board needs its `hardware_tests` and its `board_mark` written with its bring-up
          image. `record` refuses a board whose mark has no `ok`, the line by which the
          program that runs the test says that the run ended well: the Pi 3B's has none
          yet.
  - [x] tools/boards.py (write, check): (done: plan/done/phase-21-bus-and-chip-apis.md)
    - [ ] That a named test really exercises its component, beyond linking it, only a
          reader can tell.
  - [x] Each board's README (platforms/<board>/README.md) and the root README link its page... (done: plan/done/phase-21-bus-and-chip-apis.md)
  - [x] The first pages, every board above, checked by a second reader against the tree (2026-12-23). (done: plan/done/phase-21-bus-and-chip-apis.md)
    - [ ] `record` believes what it is given (the docstring and the index say so): nothing
          in an image's log says which revision it was built from.
