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

- [x] `machine` ([guide](../libraries/platform/machine/USAGE.md)): graded shippable
      (2026-12-24): a console in one line, and transfers whose buffer stays with the
      device until the driver says that it is done or stopped (decision 0250). Target
      example: `examples/machine_dma.cpp`, a disk driver on a model of a cache that the
      library brings, and a disk that does not answer.
      - [x] `machine::console_on<uart>`. The four HALs keep theirs, which hold several
        cores apart.
      - [x] `transfers_.device_writes(buffer)`, `give`, `received(512)`: the mapping, the
        two barriers and the refusal of a buffer that shares a cache line.
      - [x] `machine::testing::cached_memory<8192>`; the tests of `dwc2` keep their own.
      - [x] `machine::board_check<my_board, machine::has_dma, machine::has_console>`.
      - [ ] No driver in `hal/` uses `transfers`: each has a ring and its own record of
        what is in flight. It has run against models only.
      - [x] `tests/freestanding/device_probe.cpp` instantiates `transfers`, over coherent
        memory and over memory behind a cache (2026-12-25).
      - Holds 3: the board, the port and the domain are types of the user's own.
      - Holds 5: no example reaches inside the library or works around a defect.
- [x] `regs` ([guide](../libraries/platform/regs/USAGE.md)): graded shippable
      (2026-12-24): registers and fields said once, and named without `.template`
      (decision 0250). Target example: `examples/regs_hello.cpp`, the serial port, with a
      wait that has its bound built in, and a model whose FIFO is a lambda.
      - [x] `static constexpr bit<5> fifo_full{};` inside `flags`, with the access of the
        register or of the bits that its type names as flags.
      - [x] `uart.get(flags::fifo_full)`, and `set` with several fields in one write.
      - [x] `wait_until(uart, flags::fifo_full, false, 5ms, clock)`, on any clock.
      - [x] The use of a flag that `fields` does not list is refused by the compiler.
      - [x] A model's hooks are lambdas, `on_read` and `on_write`.
      - [x] The faults of the simulated space have a text, `describe(first.kind)`.
      - [x] `set` of a read-only field or a flag is refused inside `modify`, for a
        callback that takes `auto&`; one that takes `value<R>&` can still do it.
      - [x] `at(dma, channels{}, 3)`, one of several groups of registers.
      - [ ] The drivers use the older form, fields that are types, and `modify` with
        `value<R>&`. Both forms are kept until they are converted; new drivers use values.
      - Holds 3: the bench, a trace, a fixed address and one found at run time are each
        another bus, and the driver does not change.
      - Holds 5: no example reaches inside the library or works around a defect.
      - Held by the release check: `tests/asm_probe.cpp`.
- [x] `devicetree` ([guide](../libraries/platform/devicetree/USAGE.md)): graded shippable
      (2026-12-24): the questions that every image asks, answered in one call each
      (decision 0250). Target example: `examples/devicetree_board.cpp`, the free memory
      too, from a boot loader's pointer.
      - [x] `node.text("model")`.
      - [x] `tree.memory()`, `tree.cpus(out)` and `tree.console()`.
      - [x] Devices in use only, unless asked with `dt::every`.
      - [x] `tree.dma_address(node, address, size)`.
      - [x] `for (dt::node node : tree.nodes())`, and the same for `children()` and
        `compatible(name)`.
      - [x] `dt::blob::at(address, limit)`.
      - [x] `tree.usable_memory(also)`, or the reason why there is no answer.
        - [ ] No image starts by the new calls yet: they are tested on the trees of QEMU's
          machines and on built ones, not on a real board's.
      - Holds 3: a file, a boot loader's pointer and a fuzzer's bytes go in the same way.
      - Holds 5: an interrupt or a rate that the tree does not say is no answer.
  - [x] Fixed: `blob::interrupt` reads `interrupts-extended`, before `interrupts` when a
        node has both, and follows a nexus that is a device's interrupt parent
        (`tests/devicetree_references_test.cpp`; four new seeds for the two fixes).
  - [x] Fixed: `blob::clock_rate` has no answer behind a clock controller; it gave the
        rate of the controller's own clock. `examples/web-app/rpi.cpp` says so on its
        console, and phase 15d has the item for a Pi's own firmware.
- [x] `acpi` ([guide](../libraries/platform/acpi/USAGE.md)): graded shippable
      (2026-12-24): every table that is there, and the near memory of a processor
      (decision 0250). Target example: `examples/acpi_machine.cpp`, the tables of
      `examples/q35-tables.bin` by name, and its two nodes with their memory and
      processors.
      - [x] A translation that captures, `basic_tables`.
      - [x] `for (acpi::table table : pc)`, with `table.name()`.
      - [x] `for (acpi::entry record : acpi::entries(madt))`.
      - [x] `pc.memory_nodes()` and `pc.processor_nodes()`.
      - [x] `acpi::search(mapped, address)`.
      - [x] `pc.list_processors(out, boot)`, which says whether its list is complete.
      - [x] `pc.interrupt_input(4)`, for a legacy interrupt.
        - [ ] No image uses the new calls yet: they are tested on the tables of one QEMU
          machine and on built ones, and `search` has not run on a machine with a BIOS.
      - [x] `init` returns why there are no tables, and `describe` has a text for it.
      - Holds 5: no example reaches inside the library or works around a defect.
- [x] `pci` ([guide](../libraries/platform/pci/USAGE.md)): graded shippable (2026-12-24):
      from a kind of device to its mapped registers and interrupts in three calls, and a
      reset that gives back what the device held (decisions 0246 and 0250). Target
      example: `examples/pci_start.cpp`, a disk started, and started again after a reset
      by the same call.
      - [x] `device.kind()`, `device.is(pci::kind::nvme)` and `pc.first(pci::kind::nvme)`.
      - [x] `device.bridge()->secondary`, and `if (const auto msix = device.msix())`.
      - [x] `pc.open(place, {.bar = 0, .least = 0x1000})`, or a reason: batch 15's
        `pci::host`.
      - [x] `pci::reset_below(port, storage, now, sleep)`, also where the firmware gave
        the addresses. The table of MSI-X is not saved: the driver sends its interrupts
        again, and the result counts who has to.
        - [ ] `reset_below` has run on the simulated space only: no QEMU machine and no
          real card has been reset by it, and no driver in `hal/` calls it.
        - [ ] It does not restore extended capabilities (AER masks, latency tolerance).
      - [x] A `topology_view` on memory of the caller's.
      - [x] `sim_config` keeps the registers from before the program's first write.
      - [x] `pci::enumerate(access, first_bus, visit)`.
        - [ ] `host::all` begins at bus 0; no platform here has another.
      - Holds 3: a file, a window and a simulated machine are one `config_access` each.
      - Holds 5: no example reaches inside the library or works around a defect.
      - Held by the release check: `tests/pcie_test.cpp`, `tests/topology_test.cpp`.
  - [x] Fixed: `secondary_reset` waits for a device whose vendor reads 0000, and
        `subtree_restore` waits for the devices behind a switch, a level at a time;
        `restore` says how many functions did not answer.
- [x] `topology` ([guide](../libraries/platform/topology/USAGE.md)): graded shippable
      (2026-12-24): sets that can be gone through, and the groups that share a cache in one
      call (decision 0250). Target examples: `examples/topology_workers.cpp` and
      `examples/topology_nodes.cpp`, with no loop up to `max_cpus`.
      - [x] `for (unsigned id : workers)`, and `ours - its_core`.
      - [x] `for (cpu_group group : pc.groups(workers, 3))`, each worker in one group, which
        says whether its cache is known.
      - [x] `machine::uniform({.packages = 1, .cores = 16, .threads = 2})`, and an
        `add_cpu` that counts as `add_cache` does.
      - [x] `topology-linux` answers for a container's limit on time, `cpu_time()`, and for
        the node of a network card, `node_of_interface("eth0")`.
        - [ ] Both are tested on files in the kernel's shape only, not in a container that
          has a limit, nor on a machine with two nodes.
      - [ ] `examples/multicore-http/main.cpp` still goes through its sets with loops up to
        `max_cpus`, and does not ask for a limit on time.
      - Holds 2: the plans read as what they decide, and a wrong list is refused whole.
      - Holds 3: a machine from Linux, from a test or from a kernel is the same struct.
      - Holds 5: what does not fit is counted, and a guess says that it is one.
  - [x] Fixed: `max_caches` holds the caches of 256 cores (832; it was 64, full after some
        21 cores), and `topology-linux` tells cores apart whose `core_id` Linux repeats in
        each cluster of an Arm package. Both are shown on fake sysfs trees, not on such a
        machine.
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

- [x] `serial-bus` ([guide](../libraries/platform/serial-bus/USAGE.md)): a chip's driver
      reads like its data sheet (decision 0274; `vtr/serial_bus/driver.hpp`,
      `vtr/serial_bus/pin_spi.hpp`): registers with a number and a type, one error type,
      an address in front of data, and waits with a limit.
      `examples/serial_bus_eeprom.cpp` and the drivers of `hal/ti`, `hal/skyworks` and
      `hal/sciosense` are written with it.
      - [x] Its errors have a text for each value.
      - [x] A transfer whose result is dropped is a compiler warning.
      - [ ] `sb::spi_device flash(bus, {.chip_select = 0, .max_hz = 1'000'000});` breaks
            2: without `max_hz` it compiles, and is refused when it runs. Wanted a
            compiler error, as in `spi` below.
      - Not built, with the reasons in 0274: a transaction of two spans in the controllers
        (a second loop in each cost 104 to 374 bytes; `sb::write` copies instead),
        `bus.recover()` (a controller that can free its lines does it before it answers)
        and a full-duplex `exchange` (no driver in the tree needs one).
      - Held by the release check: `vtr/serial_bus/serial_bus.hpp spi_config`.
      - Holds 1: a register is a line that names it, and an error is returned as it came.
      - Holds 3: the bus and the delay are types that the caller gives.
      - Holds 4: the wait, the scan and a bus on pins are calls, with their limits.
      - Holds 5: the simulated bus calls a chip as a wire would, faults included.
  - [x] `rp2350`'s I2C looks at the lines after an abort that finished, as its contract said
        (`give_up`, `hal/rp2350/include/vtr/rp2350/i2c.hpp`). The datasheet (12.2.10.4)
        says only that the controller issues the STOP and flushes its FIFO, not that the
        lines are free. A device that still held SDA made the next transaction fail.
- [x] Shared: a bus's operation has no program around it (decision 0243, rule 2;
      `vtr/exec/run.hpp`). `exec::run` takes the task, the event sources and, where there
      is one, the executor, and gives back the task's result. It moves the time of the
      simulated controllers of `i2c`, `spi`, `i2s`, `pwm` and `adc`, needs no source that
      can sleep, and panics when a simulation can go no further. The guides of those five
      and of `gpio` are written with it.
- [x] Shared: the same lines on a Pico 2, and a stuck wire on a Pi 3 (decision 0243, items
      13 to 15), on register models. The boards are in 15b and 15d.
      - [x] `i2c::immediate` and `spi::immediate`: a synchronous bus as an asynchronous
            one (`i2c_immediate_test`, `spi_immediate_test`). The chip models of `hal/ti`
            serve a program's own tasks under them (`ti_tasks_test`).
      - [x] `rp2350::gpio_bank` and `rp2350::timer_clock`: its pins waited for, and its
            timer as a clock (`rp2350_tasks_test`); with them a program for a Pico 2 that
            does what the guides do (`hal/rp2350/examples/rp2350_house.cpp` on the models,
            `rp2350_house_pico2.cpp` for the chip).
      - [x] `bcm2835::bsc` looks at its two lines before a START and after a STOP, and
            answers `bus_stuck` (`bcm2835_bsc_lines_test`), for a program that gives it the
            lines. Without them a Pi 3 whose SDA is held low reads zeros.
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
            - [x] Sound as a part of the list, `pico::i2s_out<20, 18>` (decision 0278):
                  `play_a440` of `i2s`'s guide runs on it as it is, and its timer for tea,
                  `pico2_tea_timer`, is a whole program (`pico2_sound_test`,
                  `rp2350_i2s_test`, `i2s_pico2_test`). A late program is heard as
                  silence and told; the record has each way to leave with its test. Not on
                  a board.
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
            - [x] `rp2350::clocks` is made from the chip, `clocks(mapped_chip{})`, which
                  finds the six blocks itself. The GPSDO HAT's firmware is 32 bytes longer
                  by it, in its board's constructor alone; the Pico's images 8 to 16 bytes
                  shorter.
            - [x] The ADC, SPI and the chip's own temperature sensor as parts of the list:
                  `pico::adc<26>`, `pico::temperature` and `pico::spi<18, 19, 16, 17>`
                  (`pico2_adc_test`, `rp2350_adc_test`, `pico2_spi_test`), and what a list
                  must not say is refused by the compiler (`pico2_refused_1` to
                  `pico2_refused_12`). `pico2_dimmer` is a knob and a lamp. Run on
                  register models only.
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
            - [x] Text over the USB cable that powers the board (decision 0280):
                  `pico::usb_text` in the list, over the new `usb-device` and a driver of
                  the RP2350's controller. The program never waits for a computer, who
                  opens a terminal late reads the last 1,024 characters, and a panic's
                  words outlive the watchdog's restart (`pico2_usb_text_test`,
                  `pico2_start_kept_qemu`). `pico2_hello` is a first program with it. Run
                  on simulated hosts and register models only.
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
                  - [x] Second: what somebody types, `text.read_line()` and `text.read()`
                        (`usb_device::typing`, decision 0280 items 12 to 15). A line is a
                        value of up to 80 characters, given whole or not at all. The board
                        asks at each opening whether the port echoes, and once more when
                        30 lines end within a second (`usb_device_typing_uses_test`,
                        `usb_device_typing_random_test`, `pico2_typing_test`).
                        `pico2_answers` is a program with it. Run on simulated hosts only.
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
- [x] `i2c` ([guide](../libraries/platform/i2c/USAGE.md)): a register is read in one line,
      `co_await i2c::read_register<2>(chip, 0x00)`, and written in one (decision 0243;
      `vtr/i2c/chip.hpp`). `chip_at` binds a chip to the bus and to a pool that has its
      buffers, `when_ready` is the memory's wait for its chip, `vtr::from_be` makes the
      number, and `exec::run` gives back the task's result. The guide's programs are
      written with them. A program that polls too seldom is told `late`.
      - [ ] `vtr::paged_buffer_pool<> buffers(16); // before the bus, which writes to them`
            breaks 5: wanted the wrong order refused by the compiler.
      - [ ] `{.core_hz = core_hz, .restart_may_become_stop_start = true};` breaks 3:
            wanted the field in the chip's own configuration, not for the whole bus.
      - [ ] `read_register` costs 174 instructions more than the same `transfer` (943 to
            1117, Clang 20; 1600 to 1929, GCC 14: `i2c_bench` under `tools/perf/insn.py`).
            The transfer itself takes 0.12 ms at 400 kHz, and the guide says so.
      - [x] Its errors have a text each.
      - Held by the release check: `vtr/i2c/i2c.hpp device_config`.
      - Holds 3: one task runs on the simulated bus and on three families of controllers.
  - [x] The Pi's BSC says `late` when `poll()` came too late for a repeated START
        (`hal/bcm2835/include/vtr/bcm2835/bsc.hpp`), and `missed_restarts()` tells it from
        other faults. It was a success, with another register's bytes from a chip that
        forgets its register at a STOP. `restart_may_become_stop_start` allows it for chips
        that do not mind; QEMU needs it. A read that ended before any poll saw how it began
        is `late` too, since nothing shows whether a STOP came before it.
- [x] `spi` ([guide](../libraries/platform/spi/USAGE.md)): a command and its answer are one
      line, `co_await spi::command<3>(flash, 0x9f)`, and a command with its data another
      (decision 0243; `vtr/spi/chip.hpp`). `chip_at` binds a chip to the bus and to a pool
      that has its buffers, and `silent` tells an answer that no chip sent. The guide's
      programs are written with them.
      - [ ] A display's command with a picture behind it, larger than one buffer: "a chip
            select held across transactions" breaks 4: wanted `chip.hold()`.
      - [ ] `auto converter = spi::chip_at(bus, buffers, {.chip_select = 0, .max_hz = 1'000'000});`
            breaks 2: wanted a compiler error for a missing `max_hz`.
      - [ ] A command of several bytes, as a flash chip's reading wants: only `transfer`
            sends one. Wanted `spi::command<64>(flash, std::array{...})`.
      - [ ] `vtr::paged_buffer_pool<> buffers(16); // before the bus, which writes to them`
            breaks 5, as in `i2c` above.
      - [x] Its errors have a text each.
      - Held by the release check: `vtr/spi/spi.hpp device_config`.
      - Holds 3: the same task runs on the simulated bus and on a board's.
- [x] `i2s` ([guide](../libraries/platform/i2s/USAGE.md)): a sound is a function of frames,
      `co_await i2s::play(port, memory, fill)` with `frame = {sample, sample};`, and
      `co_await i2s::record(port, memory, look)` with
      `for (const auto [left, right] : block)` (decision 0274; `vtr/i2s/stream.hpp`). The
      tone and the meter are written with them, with no buffer and no second task.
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
      - Holds 2: what ended a sound is returned, with a text for each.
      - [x] The guide's programs are run by `exec::run` (decision 0243), and need no loop
            of their own.
      - [x] Its errors have a text each.
      - Held by the release check: `vtr/i2s/i2s.hpp stream_config`.
      - Holds 3: one task plays on the simulated port and on a board's.
      - Holds 5: a gap is reported in both directions.
- [x] `gpio` ([guide](../libraries/platform/gpio/USAGE.md)): a button is
      `gpio::button button(pin, time);` and `co_await button.pressed()` (decision 0243;
      `vtr/gpio/button.hpp`), and a wait with a limit is one line with `io::within`. The
      guide's programs are written with them and with `exec::run`.
      - [x] A long press, a double press and a repeat while a button is held are made of
            `co_await button.released(stop)` (decision 0274; `examples/gpio_dimmer.cpp`).
      - [x] `pressed()` and `released()` are awaiters, without a frame of their own.
      - [x] Its errors have a text each.
      - [ ] `pi::gpio_bank<registers, true> pins(registers(0x3f20'0000)); // true: with edges`
            breaks 1: a bare `true`. Wanted: a bank whose pins have edges when a program
            waits for one, as `rp2350`'s do.
      - Holds 2: a wait says how it ended, and each error has a text.
      - Holds 4: a button, a long press and a wait with a limit are calls.
      - Held by the release check: `vtr/gpio/gpio.hpp pad_config`, `tests/asm_probe.cpp`.
      - Holds 3: a capability that a chip lacks does not compile, and a write is one store.
      - Holds 5: an edge between two waits is kept.
- [x] `pwm` ([guide](../libraries/platform/pwm/USAGE.md)): a waveform is said as people
      say it, `pwm::pulse(milliseconds(20), microseconds(1500))` and
      `pwm::duty(25'000, 0.30)` (decision 0243; `vtr/pwm/say.hpp`). The guide's programs
      are written with them and with `exec::run`.
      - [x] How the wire is connected is said once, `pwm::attach_inverted(timer, 0)`
            (decision 0274; `vtr/pwm/inverted.hpp`).
      - [ ] `pi::pwm_block timer(registers(0x3f20'c000), clocks, clock);` breaks 1: the
            addresses of the chip's blocks. Wanted: a board that knows its own.
      - [x] The guide's fan reads its TMP117 with `ti::tmp117::thermometer`, which asks for
            the chip's identity before it writes to it. It is a program for a Pico 2 too
            (`pico2_cooler`, `pwm_pico2_test`).
      - [x] Its errors have a text each.
      - Holds 2: a waveform is said in hertz and parts, or as a pulse.
      - Holds 4: what a servo, a lamp and a fan need is there; the rest is in "Not
        supported".
      - Holds 3: one set of calls for each controller, and `quantize` asks without acting.
      - Holds 5: the simulated timer cut no pulse in 1151 changes at random times.
- [x] `adc` ([guide](../libraries/platform/adc/USAGE.md)): a reading is in volts,
      `co_await adc::read_volts(input)`, and so is a series, `adc::measure(input, memory,
      1000)`, which is whole or `samples_lost` (decision 0243; `vtr/adc/volts.hpp`). The
      guide's programs are written with them and with `exec::run`, without an adapter for
      the simulated converter's time.
      - [ ] `adc::samples<100> memory; // before the converter, which writes to it` breaks
            5, as in `i2c` above.
      - [ ] What is in front of the pin is undone at each use. Wanted
            `adc::read_volts(input, adc::divided_by(2))`.
      - [x] Its errors have a text each.
      - Holds 3: the channel brings its scale, so one task runs on any converter.
      - Holds 5: a hole in a capture is reported.

### Batch 14, CPUs and SoCs (from phase 12m)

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
      - [x] A device that held its line re-entered the handler for ever, and no coroutine
        ran to serve it (a water meter without its clear ran into the 55 s of
        `cm_guides_qemu`). The handler shuts the line now, and `enable_line` opens it
        (`cm_held_line_qemu`).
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
      - [x] `scanner = port.connect();` over an open stream gives an open one, where the move
        assignment closed the port that both shared; an overrun counts once, not twice; and
        `open` reads DR after it turned the FIFOs on, without which QEMU took no more
        characters (`accept_input` in `hw/char/pl011.c`), so that `kernel_guides_virt_qemu`
        hung in 1 of 5 runs under load (`arm_test`).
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
- [x] A `wait` that goes to sleep opens its line, on `cortex_m`, `riscv`'s PLIC, `aarch64`'s
      level SPIs and the Pi's controller, where the program had to call `enable_line`,
      `rearm_spi` or `rearm_irq` after each interrupt, and a forgotten call left the line
      silent. Decision 0237 has the rule, its exceptions, what was rejected and the measured
      cost. The wish is Claude's, from the friction of `cortex_m`'s guide.
      - Each machine that shuts lines has a source of its own (`cortex_m::interrupt_source`
        and so on). What makes a line one that is shut takes that type, so the plain
        `exec::interrupt_source` does not compile there.
      - Held by `executor_interrupt_gate_test`, `executor_interrupt_spin_test`,
        `cm_held_line_qemu`, `rv_plic_qemu`, `kernel_bcm_raspi3b_qemu` and
        `kernel_level_spi_virt_qemu`.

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
  - [x] A chip that lost its power is noticed by the next DCO step, which gives `restarted`
        and writes no numerator (decision 0243, item 11). Before, the step reported success
        and its bytes went to other registers. The look is DEVICE_READY and the sticky
        SYSINCAL, which makes a step 8 transactions instead of 2 (`skyworks_test`,
        `examples/skyworks_power.cpp`). That a real chip's start leaves the flag up is
        phase 15b's to see.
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
      - [x] `e1000::card` starts with one call, takes its memory itself, sleeps between
            interrupts and notices within a second that the card is gone (decision 0246,
            item 7; `e1000_card_test`, `guides_e1000_qemu`). `virtio`'s guide still has its
            `vm_card`: that driver is in hello-web's image.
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
      - [x] `exec::on_line` takes a `gem_device` as it is: it calls `acknowledge()` after
            an interrupt, which lets the level interrupt go. `poll()` does not, or every
            round of the loop would read a register (`executor_on_line_test`,
            `kernel_guides_cadence_qemu`).
      - [ ] `exec::on_line` refuses, when it compiles, a device whose `acknowledge()` it
            cannot use. And one `run` for the takers of `usb::sockets` and a network,
            which a program now starts one by one.
      - [x] `describe(started.error())` says why the controller does not start, the model is
            `<vtr/cadence/testing/sim_gem.hpp>` for a program's own tests, and `gem_config`
            has `valid()`.
      - [x] `co_await port.read_line(room)`, for every serial port: `vtr::serial-port`
            over the receivers of the PL011, the mini UART and the Cadence UART (decision
            0273, items 7 to 10; `serial_port_test`, `serial_port_fuzz`, `cadence_test`,
            `kernel_scale_display_qemu` on the PL011).
        - [x] `co_await port.write("S\r\n")` does not hold the loop, and `ask()` gives the
              line that answers, over the PL011, the mini UART and the Cadence UART
              (decision 0273, items 13 and 14; `serial_port_write_test`,
              `serial_port_ask_test`, `raspberry_pi_serial_port_test`, the example
              `parcel_scale`).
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
      - [x] `usb::root_watcher` (`vtr/usb/root_watch.hpp`) watches a controller's root
            ports, gives out the addresses and tries a device twice. It replaces the
            guide's `watch`, with its table of ports, and its wait of 5 s for each device
            that hangs. Built as designed below, but for these:
        - A second try gives way also to a device that was lost, and to another `run` that
          waits for address 0 while this try has it. Without the second, the bound of two
          `run`s did not hold.
        - A device that is gone is told before one that came, so a sink with room for one
          stick has let go of it when it shows at the other half of its socket.
        - What `connected` and `failed` throw comes out of `run`; the next `run` goes on.
        - Two readers had the guide's new part. The newcomer's program, a count of
          keyboards over two `run`s, compiled and printed what it should at its first
          run. The second reader found that a throw of `failed` for a lack of memory was
          taken for the watcher's own, and that a second try gave way to another `run`
          though its device had an address by then; both are fixed. It also found 17
          sentences or lines of the example that were wrong for a reader's program.
        - `sim_host` and the test model of `dwc2` answered a silent or a broken device as
          one that refuses. Both now tell the three apart.
        - What a program writes is `hal/xhci/examples/xhci_watch.cpp`, whole but for the
          bench. It prints each arrival and loss, "the stick: not connected" once the
          stick is pulled out, and "timed out" for a mute device:

          ```cpp
          // Tells what comes and goes, and reads one stick until it is pulled out.
          struct ports_sink {
            bench::driver& controller;
            vtr::exec::executor& time;
            vtr::io::cancel_token stop;
            usb::msc::disk<bench::driver, vtr::exec::executor> disk{controller, time};
            vtr::exec::task_scope reader{time};
            usb::device stick{};
            usb::place where{};

            void connected(usb::place at, const usb::device& found,
                           std::span<const std::byte> configuration) {
              std::println("port {}: {:04x}:{:04x}", at.port, found.descriptor.vendor,
                           found.descriptor.product);
              const auto storage = usb::msc::find_storage(configuration);
              if (!storage || reader.live() != 0)
                return;
              stick = found;
              where = at;
              try {
                if (reader.spawn(read_on(*storage)))
                  return;
              } catch (const vtr::out_of_space&) { // for the task itself
              }
              std::println("port {}: no memory to read it", at.port);
            }
            vtr::task<void> disconnected(usb::place at) {
              std::println("port {}: gone", at.port);
              if (at == where)
                co_await reader.join(); // from here on nothing uses `stick`
            }
            void failed(usb::place at, vtr::io::error why) {
              std::println("port {}: {}", at.port, to_string(why));
            }

            vtr::task<void> read_on(usb::msc::storage_function function) try {
              const auto ready = co_await disk.start(stick, function, stop);
              if (!ready) {
                std::println("the stick: {}", to_string(ready.error()));
                co_return;
              }
              vtr::lease block = vtr::lease::borrow(stick_memory);
              while (!stop.requested()) { // the first block, ten times a second
                block.clear();
                auto got = co_await disk.read_blocks(0, 1, std::move(block), stop);
                block = std::move(got.buffer);
                co_await time.sleep_for(milliseconds(100), stop);
              }
            } catch (const vtr::failure& lost) {
              std::println("the stick: {}", lost.what());
            }
          };

          vtr::task<void> watch(bench& on, vtr::io::cancel_token stop) {
            static ports_sink sink{on.controller, on.executor, stop};
            static usb::root_watcher ports(on.controller, on.executor, sink);
            vtr::lease scratch = vtr::lease::borrow(usb_memory);
            co_await ports.run(scratch, stop);
            co_await sink.reader.join();
          }
          ```

          With two devices at a time the call is
          `vtr::when_all(ports.run(one, stop), ports.run(two, stop))`, each `run` with a
          `scratch` of its own. The sink stays as it is.
        - Is it shorter? `watch` and `meet` were 62 lines, and only printed. The same on
          the watcher is about 20: `connected` without the stick, `disconnected` without
          the join, `failed`, and `watch`. The rest above uses the stick, which the old
          program did not do. No address, port loop, try or `meet` is left.
        - The sink. `connected` is a plain function, so it cannot keep the watcher from
          the ports: it copies `device`, starts a task and returns. `configuration` lies
          in `scratch` and is good until then. A request to a device that is gone ends
          with `not_connected`, which is how the task learns of it. `disconnected` may
          come while that task still runs, and returns only when nothing uses the `device`
          any more. Until then nobody gets its address, its port is left alone, and this
          `run` serves no other port, though it looks at them.
        - `failed(place, why)` comes once the tries are used up: `timed_out` (mute), the
          transfer errors, `io_failure` (a descriptor that does not parse),
          `message_too_long` (a configuration larger than `scratch`, not tried again) and
          `no_buffer_space` (no memory for a frame, or no address free). A device that
          failed for any reason but the last is asked nothing more until it is pulled out.
          `no_buffer_space` alone is not the device's fault: it is told once, uses up no
          try, and `run` tries that port again every 250 ms, so `connected` may still
          follow. A device that was never `connected` gets no `disconnected`, and of one
          that left during its try nothing is told.
        - `usb::place` is {the hub's address, 0 for the controller itself; the port}, two
          bytes, comparable, so that one sink can serve a hub's ports as well.
        - [x] The devices behind hubs come to one place too: `usb::sockets` (decision 0246)
              enumerates them, at an address of the bus below, and offers them to its takers
              with those of the root ports. `hub_watcher` keeps its own sink.
        - Address 0 and the addresses are kept by one object, `usb::shared_bus`: which
          device is at address 0 (hub and port), whether an enumeration holds it, a
          disable that a hub still owes, and 128 bits for the addresses in use. It passes
          requests on to the controller and is a `host_controller` itself. `root_watcher`
          has one, `bus()`, which a program gives to its `hub_device`s. A root port or a
          hub's port on it takes address 0 before its reset and lets go after SET_ADDRESS,
          or once the port is off; the others look again every 10 ms. Whoever is next
          first sends the disable that is owed. For all that goes through the bus this
          closes 13f's open hazard, with one record in place of the one planned there.
        - What the bus does not close: a hub or an enumeration that uses the controller
          past it. A record in the controller itself would catch that, but adds a field of
          about 32 bytes, and code, to every image with USB, with one device or many.
        - Addresses: the bus gives the highest one that is free, and takes it back after
          `disconnected`. The hubs' sinks choose theirs today; on the bus,
          `enumerate_port` refuses one in use (`invalid_argument`), so no two devices have
          the same. With all 127 in use the next device is `failed`. The hazard behind
          this, in any program today: a `device` that is kept after its address went to
          another one sends its requests, writes included, to that one.
        - Tries. The first has 1 s for all its requests together: a working device needs
          about 10 ms, and USB 2.0 9.2.6.4 allows 500 ms for one. The second has 5 s for
          each request, as today. It waits until every other port has been looked at and
          has had its first try, and gives way when another port has news; then it begins
          again. It gives way three times, and the fourth time runs to its end, so that
          one loose plug cannot put off a slow device for ever.
        - The ports are looked at every 100 ms, also during a try and during
          `disconnected`, by a second task beside it (`vtr::when_all`). So a failed device
          that is exchanged is found, unless its port was empty for less than 100 ms. The
          port alone does not tell: one that is off reads "connected, not enabled" before
          and after, and a USB 3 port is never off. For a device in use no gap is too
          short, since the driver ended it: `host.has(address)` on xHCI, a search in the
          slots, and a port that is off on DWC2.
        - A record of each port's changes in the driver would close those 100 ms, for
          about 32 bytes and a few instructions in every image with xHCI (a bit for each
          of 255 ports; an estimate, not built). Not worth it: a hand is slower, and a
          loose plug that settles has two tries.
        - The bounds, from plugging in until `connected`, while another device fails; the
          contract checks them. The device's own part is 0.1 s to settle, 0.06 s of reset
          and 0.01 s of requests. The 163 ms measured before were with a stick that is
          mute after its address.

          | The other device is mute | one `run` | two `run`s |
          |---|---|---|
          | from its first request | 1.5 s | 1.5 s |
          | after its address | 1.5 s | 0.4 s |
          | in its second try, either way | 0.4 s | 0.4 s |

          Each further device that fails at the same moment adds 1.2 s to one `run`. A
          device that is mute from the start holds address 0 for its 1 s, so a second
          `run` gains nothing there. A second try that has given way three times is not cut
          short: 5.4 s then, for a device that is mute.
        - `stop` ends `run` at once, also in a try. The devices stay and the sink is not
          told. When the controller has stopped, `run` ends after `disconnected` for each
          device. `stop.requested()` says which of the two it was.
        - A socket with a USB 2 and a USB 3 half is two ports. A stick that shows at the
          USB 2 one first is `connected` there only if it stays through the 0.1 s and the
          try; then it is `disconnected` there and `connected` at the other place. If it
          leaves earlier, the sink hears only of the second. A USB 3 hub is two devices,
          one at each, and stays so.
        - Memory. The object: two bytes for each port that the controller can have (255 on
          xHCI, 1 on DWC2), the bus and the counts, at most 640 bytes on xHCI and 128 on
          DWC2, on 64 bits (`static_assert`s in the tests). `run`'s frame while nothing
          happens: 192 bytes with Clang and 248 with GCC. A try takes frames of its own
          while it lasts, as `enumerate` does. Nothing else is allocated.
        - What `enumerate` has to give for it: a call at the moment its device has an
          address, as a compile-time rule whose default is today's code. An image that
          only enumerates, or has only a hub, stays at +0 bytes.
        - It needs a defect of `xhci` fixed (branch `xhci-exchange`): a USB 3 device
          exchanged between two polls kept its slot.
        - Proof: one contract over `usb`'s model, `xhci`'s and `dwc2`'s, for one `run` and
          for two: a device mute from its first request, and one mute after its address,
          each with the time until another port's device is reported; what the sink is
          told in each failing case; a mute device gets two tries and no third until it is
          pulled out; a port that flaps for good beside a slow device, which is met all
          the same; one that needs 900 ms for an answer and one that needs 3 s; a contact
          broken at each moment of a try; a failed device exchanged during another port's
          try; a second try that gives way; a stick that moves from the USB 2 to the USB 3
          port; a task that still uses its `device` when `disconnected` comes, and the
          address meanwhile; 127 addresses in use; two hubs and a root port at once; a hub
          that owes a disable; a stop in each step; a refused frame at each step; a
          controller that stops. Then `xhci_watch` on it, a boot with a stick plugged in
          while the image runs, frame budgets, and +0 bytes for an image that only
          enumerates.
        - Not in it: `rpi_usb.hpp`. Its supervisor already looks at the port every 250 ms
          and starts its one function again; a second watcher would do that twice. It may
          take the shorter first try later.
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
  - [x] A manifest per board (`platforms/support/rpi-3b.json` and eleven more): the board,
        its phase, and one row per function (CPU, timer, interrupt controller, console,
        GPIO, network, storage, USB, clocks, the stack the image links), each naming the
        component and, for a planned one, the plan item. The portable rows come from the
        image's CMake link graph, not typed in; the names are those of the CMake files'
        own component list, and an unknown one is an error.
  - [x] Recorded hardware runs, `platforms/support/hardware-runs.json`: per board and
        test, the revision, date and result, written by `boards.py record` from the run's
        log, so a hand edit is never needed; the only input that is not computed from the
        tree. The log of each test's last passed run and of every failed one is kept
        beside it (`platforms/support/runs/`), without addresses, ids or the machine's
        names, and the page quotes the lines that make it a pass. `record` refuses a log
        without the manifest's `board_mark`, the line that no emulator prints.
    - [x] The first runs: six on a real Hyper-V, 2026-12-23, all passed (the timer, four
          cores, the screen, the disks, the reset, and hello-web asked over the network).
    - [x] The web application itself (`web_app_hyperv`), 5,500 requests, and hello-web again
          from the same commit (2026-12-23). hello-web's first run there failed at the name,
          which 13g has as an open item; the second passed.
    - [ ] Hyper-V: no recorded run changes an adapter or removes a disk under load.
    - [ ] The other boards. The Pi 3B's tests are those of 13k's check sheet; every other
          board needs its `hardware_tests` and its `board_mark` written with its bring-up
          image. `record` refuses a board whose mark has no `ok`, the line by which the
          program that runs the test says that the run ended well: the Pi 3B's has none
          yet.
  - [x] `tools/boards.py` (`write`, `check`): computes each row's level from the manifest,
        the registered tests and what their images link (read from the CMake files, so no
        build tree is needed), the plan's open items and the hardware runs, and writes a
        page per board (`platforms/support/rpi-3b.md`): a table of function, component,
        level and the evidence (test or plan item) per row, a one-line summary (rows per
        level), and `platforms/support/README.md`, an index with one line per board and
        its counts. A manifest that names a test which does not boot the board's emulator,
        or does not link the component, is refused. `check` fails when a page is stale;
        `ci.sh deps` runs it, as for `PLAN.md`'s generated section. Tested in
        `tools/tests/test_boards.py`, with mutations.
    - [ ] That a named test really exercises its component, beyond linking it, only a
          reader can tell.
  - [x] Each board's README (`platforms/<board>/README.md`) and the root README link its
        page; `.claude/skills/add-board/SKILL.md` says a new board adds its manifest in
        the same commit, and the hardware phases (15 to 15h) say a bring-up records its
        runs.
  - [x] The first pages, every board above, checked by a second reader against the tree
        (2026-12-23). The reader read every "emulated" row of the twelve pages and a
        sample of the others, but not the tests behind the "modeled" rows. The author
        sampled those, up to three a board where there are any: their case names and
        models, not every line; each drives the driver against a register model or a
        simulated host. The reader's nine findings held, but for one part: `stability` has
        a test, on the boards' simulated twin, so it is "modeled" and not "host-tested".
        All are applied.
    - [x] The "tested" rows of the Hyper-V page, by a second reader against the kept logs
          (2026-12-23): 12 of 13 functions and 25 of 26 libraries hold. `linklocal` did
          not (the step asks an IPv6 address, the library is IPv4's): it is "emulated"
          now. The screen's row rested on the image reading its own memory: the picture
          that Hyper-V took is kept beside the log. `record` could call a failed run
          passed; it now needs the runner's word, no [FAIL] line and the program's exit
          status 0. The failed run and its log are on the page. All seven kept logs, made
          again from the raw ones, meet the stricter expectations, without a new boot.
          Exit statuses were not noted when these runs were made: the records have none,
          and the page says so.
    - [ ] `record` believes what it is given (the docstring and the index say so): nothing
          in an image's log says which revision it was built from.
