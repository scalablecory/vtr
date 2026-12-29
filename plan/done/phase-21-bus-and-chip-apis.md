# Phase 21: APIs from their examples, buses, chips and boards: what is done

Moved word for word from [the open file](../phase-21-bus-and-chip-apis.md).

## Batch 9, platform, the machine (from phase 12m)

- [x] `machine` ([guide](../../libraries/platform/machine/USAGE.md)): graded shippable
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
      - [x] `tests/freestanding/device_probe.cpp` instantiates `transfers`, over coherent
        memory and over memory behind a cache (2026-12-25).
      - Holds 3: the board, the port and the domain are types of the user's own.
      - Holds 5: no example reaches inside the library or works around a defect.
- [x] `regs` ([guide](../../libraries/platform/regs/USAGE.md)): graded shippable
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
      - Holds 3: the bench, a trace, a fixed address and one found at run time are each
        another bus, and the driver does not change.
      - Holds 5: no example reaches inside the library or works around a defect.
      - Held by the release check: `tests/asm_probe.cpp`.
- [x] `devicetree` ([guide](../../libraries/platform/devicetree/USAGE.md)): graded shippable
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
      - Holds 3: a file, a boot loader's pointer and a fuzzer's bytes go in the same way.
      - Holds 5: an interrupt or a rate that the tree does not say is no answer.
  - [x] Fixed: `blob::interrupt` reads `interrupts-extended`, before `interrupts` when a
        node has both, and follows a nexus that is a device's interrupt parent
        (`tests/devicetree_references_test.cpp`; four new seeds for the two fixes).
  - [x] Fixed: `blob::clock_rate` has no answer behind a clock controller; it gave the
        rate of the controller's own clock. `examples/web-app/rpi.cpp` says so on its
        console, and phase 15d has the item for a Pi's own firmware.
- [x] `acpi` ([guide](../../libraries/platform/acpi/USAGE.md)): graded shippable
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
      - [x] `init` returns why there are no tables, and `describe` has a text for it.
      - Holds 5: no example reaches inside the library or works around a defect.
- [x] `pci` ([guide](../../libraries/platform/pci/USAGE.md)): graded shippable (2026-12-24):
      from a kind of device to its mapped registers and interrupts in three calls, and a
      reset that gives back what the device held (decisions 0246 and 0250). Target
      example: `examples/pci_start.cpp`, a disk started, and started again after a reset
      by the same call.
      - [x] `device.kind()`, `device.is(pci::kind::nvme)` and `pc.first(pci::kind::nvme)`.
      - [x] `device.bridge()->secondary`, and `if (const auto msix = device.msix())`.
      - [x] `pc.open(place, {.bar = 0, .least = 0x1000})`, or a reason: batch 15's
        `pci::host`.
      - [x] A `topology_view` on memory of the caller's.
      - [x] `sim_config` keeps the registers from before the program's first write.
      - Holds 3: a file, a window and a simulated machine are one `config_access` each.
      - Holds 5: no example reaches inside the library or works around a defect.
      - Held by the release check: `tests/pcie_test.cpp`, `tests/topology_test.cpp`.
  - [x] Fixed: `secondary_reset` waits for a device whose vendor reads 0000, and
        `subtree_restore` waits for the devices behind a switch, a level at a time;
        `restore` says how many functions did not answer.
- [x] `topology` ([guide](../../libraries/platform/topology/USAGE.md)): graded shippable
      (2026-12-24): sets that can be gone through, and the groups that share a cache in one
      call (decision 0250). Target examples: `examples/topology_workers.cpp` and
      `examples/topology_nodes.cpp`, with no loop up to `max_cpus`.
      - [x] `for (unsigned id : workers)`, and `ours - its_core`.
      - [x] `for (cpu_group group : pc.groups(workers, 3))`, each worker in one group, which
        says whether its cache is known.
      - [x] `machine::uniform({.packages = 1, .cores = 16, .threads = 2})`, and an
        `add_cpu` that counts as `add_cache` does.
      - Holds 2: the plans read as what they decide, and a wrong list is refused whole.
      - Holds 3: a machine from Linux, from a test or from a kernel is the same struct.
      - Holds 5: what does not fit is counted, and a guess says that it is one.
  - [x] Fixed: `max_caches` holds the caches of 256 cores (832; it was 64, full after some
        21 cores), and `topology-linux` tells cores apart whose `core_id` Linux repeats in
        each cluster of an Arm package. Both are shown on fake sysfs trees, not on such a
        machine.

## Batch 10, platform, the buses (from phase 12m)

- [x] `serial-bus` ([guide](../../libraries/platform/serial-bus/USAGE.md)): a chip's driver
      reads like its data sheet (decision 0274; `vtr/serial_bus/driver.hpp`,
      `vtr/serial_bus/pin_spi.hpp`): registers with a number and a type, one error type,
      an address in front of data, and waits with a limit.
      `examples/serial_bus_eeprom.cpp` and the drivers of `hal/ti`, `hal/skyworks` and
      `hal/sciosense` are written with it.
      - [x] Its errors have a text for each value.
      - [x] A transfer whose result is dropped is a compiler warning.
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
- Under "There is no rp2350::board, as 0246's raspberry-pi has for a Pi":
  - [x] Sound as a part of the list, `pico::i2s_out<20, 18>` (decision 0278):
        `play_a440` of `i2s`'s guide runs on it as it is, and its timer for tea,
        `pico2_tea_timer`, is a whole program (`pico2_sound_test`,
        `rp2350_i2s_test`, `i2s_pico2_test`). A late program is heard as
        silence and told; the record has each way to leave with its test. Not on
        a board.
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
  - [x] Text over the USB cable that powers the board (decision 0280):
        `pico::usb_text` in the list, over the new `usb-device` and a driver of
        the RP2350's controller. The program never waits for a computer, who
        opens a terminal late reads the last 1,024 characters, and a panic's
        words outlive the watchdog's restart (`pico2_usb_text_test`,
        `pico2_start_kept_qemu`). `pico2_hello` is a first program with it. Run
        on simulated hosts and register models only.
- Under "Text over the USB cable that powers the board (decision 0280)":
  - [x] Second: what somebody types, `text.read_line()` and `text.read()`
        (`usb_device::typing`, decision 0280 items 12 to 15). A line is a
        value of up to 80 characters, given whole or not at all. The board
        asks at each opening whether the port echoes, and once more when
        30 lines end within a second (`usb_device_typing_uses_test`,
        `usb_device_typing_random_test`, `pico2_typing_test`).
        `pico2_answers` is a program with it. Run on simulated hosts only.
- [x] `i2c` ([guide](../../libraries/platform/i2c/USAGE.md)): a register is read in one line,
      `co_await i2c::read_register<2>(chip, 0x00)`, and written in one (decision 0243;
      `vtr/i2c/chip.hpp`). `chip_at` binds a chip to the bus and to a pool that has its
      buffers, `when_ready` is the memory's wait for its chip, `vtr::from_be` makes the
      number, and `exec::run` gives back the task's result. The guide's programs are
      written with them. A program that polls too seldom is told `late`.
      - [x] Its errors have a text each.
      - Held by the release check: `vtr/i2c/i2c.hpp device_config`.
      - Holds 3: one task runs on the simulated bus and on three families of controllers.
  - [x] The Pi's BSC says `late` when `poll()` came too late for a repeated START
        (`hal/bcm2835/include/vtr/bcm2835/bsc.hpp`), and `missed_restarts()` tells it from
        other faults. It was a success, with another register's bytes from a chip that
        forgets its register at a STOP. `restart_may_become_stop_start` allows it for chips
        that do not mind; QEMU needs it. A read that ended before any poll saw how it began
        is `late` too, since nothing shows whether a STOP came before it.
- [x] `spi` ([guide](../../libraries/platform/spi/USAGE.md)): a command and its answer are one
      line, `co_await spi::command<3>(flash, 0x9f)`, and a command with its data another
      (decision 0243; `vtr/spi/chip.hpp`). `chip_at` binds a chip to the bus and to a pool
      that has its buffers, and `silent` tells an answer that no chip sent. The guide's
      programs are written with them.
      - [x] Its errors have a text each.
      - Held by the release check: `vtr/spi/spi.hpp device_config`.
      - Holds 3: the same task runs on the simulated bus and on a board's.
- [x] `i2s` ([guide](../../libraries/platform/i2s/USAGE.md)): a sound is a function of frames,
      `co_await i2s::play(port, memory, fill)` with `frame = {sample, sample};`, and
      `co_await i2s::record(port, memory, look)` with
      `for (const auto [left, right] : block)` (decision 0274; `vtr/i2s/stream.hpp`). The
      tone and the meter are written with them, with no buffer and no second task.
      - Holds 2: what ended a sound is returned, with a text for each.
      - [x] The guide's programs are run by `exec::run` (decision 0243), and need no loop
            of their own.
      - [x] Its errors have a text each.
      - Held by the release check: `vtr/i2s/i2s.hpp stream_config`.
      - Holds 3: one task plays on the simulated port and on a board's.
      - Holds 5: a gap is reported in both directions.
- [x] `gpio` ([guide](../../libraries/platform/gpio/USAGE.md)): a button is
      `gpio::button button(pin, time);` and `co_await button.pressed()` (decision 0243;
      `vtr/gpio/button.hpp`), and a wait with a limit is one line with `io::within`. The
      guide's programs are written with them and with `exec::run`.
      - [x] A long press, a double press and a repeat while a button is held are made of
            `co_await button.released(stop)` (decision 0274; `examples/gpio_dimmer.cpp`).
      - [x] `pressed()` and `released()` are awaiters, without a frame of their own.
      - [x] Its errors have a text each.
      - Holds 2: a wait says how it ended, and each error has a text.
      - Holds 4: a button, a long press and a wait with a limit are calls.
      - Held by the release check: `vtr/gpio/gpio.hpp pad_config`, `tests/asm_probe.cpp`.
      - Holds 3: a capability that a chip lacks does not compile, and a write is one store.
      - Holds 5: an edge between two waits is kept.
- [x] `pwm` ([guide](../../libraries/platform/pwm/USAGE.md)): a waveform is said as people
      say it, `pwm::pulse(milliseconds(20), microseconds(1500))` and
      `pwm::duty(25'000, 0.30)` (decision 0243; `vtr/pwm/say.hpp`). The guide's programs
      are written with them and with `exec::run`.
      - [x] How the wire is connected is said once, `pwm::attach_inverted(timer, 0)`
            (decision 0274; `vtr/pwm/inverted.hpp`).
      - [x] The guide's fan reads its TMP117 with `ti::tmp117::thermometer`, which asks for
            the chip's identity before it writes to it. It is a program for a Pico 2 too
            (`pico2_cooler`, `pwm_pico2_test`).
      - [x] Its errors have a text each.
      - Holds 2: a waveform is said in hertz and parts, or as a pulse.
      - Holds 4: what a servo, a lamp and a fan need is there; the rest is in "Not
        supported".
      - Holds 3: one set of calls for each controller, and `quantize` asks without acting.
      - Holds 5: the simulated timer cut no pulse in 1151 changes at random times.
- [x] `adc` ([guide](../../libraries/platform/adc/USAGE.md)): a reading is in volts,
      `co_await adc::read_volts(input)`, and so is a series, `adc::measure(input, memory,
      1000)`, which is whole or `samples_lost` (decision 0243; `vtr/adc/volts.hpp`). The
      guide's programs are written with them and with `exec::run`, without an adapter for
      the simulated converter's time.
      - [x] Its errors have a text each.
      - Holds 3: the channel brings its scale, so one task runs on any converter.
      - Holds 5: a hole in a capture is reported.

## Batch 14, CPUs and SoCs (from phase 12m)

- Under "cortex_m (guide)":
  - [x] A device that held its line re-entered the handler for ever, and no coroutine
    ran to serve it (a water meter without its clear ran into the 55 s of
    `cm_guides_qemu`). The handler shuts the line now, and `enable_line` opens it
    (`cm_held_line_qemu`).
- Under "arm (guide): a serial port that brings its own interrupt, and says where a character was lost":
  - [x] `scanner = port.connect();` over an open stream gives an open one, where the move
    assignment closed the port that both shared; an overrun counts once, not twice; and
    `open` reads DR after it turned the FIFOs on, without which QEMU took no more
    characters (`accept_input` in `hw/char/pl011.c`), so that `kernel_guides_virt_qemu`
    hung in 1 of 5 runs under load (`arm_test`).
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

## Batch 15, device drivers (from phase 12m)

- Under "skyworks (guide)":
  - [x] A chip that lost its power is noticed by the next DCO step, which gives `restarted`
        and writes no numerator (decision 0243, item 11). Before, the step reported success
        and its bytes went to other registers. The look is DEVICE_READY and the sticky
        SYSINCAL, which makes a step 8 transactions instead of 2 (`skyworks_test`,
        `examples/skyworks_power.cpp`). That a real chip's start leaves the flag up is
        phase 15b's to see.
- Under "e1000 (guide)":
  - [x] `e1000::card` starts with one call, takes its memory itself, sleeps between
        interrupts and notices within a second that the card is gone (decision 0246,
        item 7; `e1000_card_test`, `guides_e1000_qemu`). `virtio`'s guide still has its
        `vm_card`: that driver is in hello-web's image.
- Under "cadence (guide)":
  - [x] `exec::on_line` takes a `gem_device` as it is: it calls `acknowledge()` after
        an interrupt, which lets the level interrupt go. `poll()` does not, or every
        round of the loop would read a register (`executor_on_line_test`,
        `kernel_guides_cadence_qemu`).
  - [x] `co_await port.read_line(room)`, for every serial port: `vtr::serial-port`
        over the receivers of the PL011, the mini UART and the Cadence UART (decision
        0273, items 7 to 10; `serial_port_test`, `serial_port_fuzz`, `cadence_test`,
        `kernel_scale_display_qemu` on the PL011).
- Under "co_await port.read_line(room), for every serial port":
  - [x] `co_await port.write("S\r\n")` does not hold the loop, and `ask()` gives the
        line that answers, over the PL011, the mini UART and the Cadence UART
        (decision 0273, items 13 and 14; `serial_port_write_test`,
        `serial_port_ask_test`, `raspberry_pi_serial_port_test`, the example
        `parcel_scale`).
- Under "xhci (guide)":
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

## Board pages (from phase 12n)

- Under "Batch 1, the machinery and the pages":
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
