# Phase 13f: The drivers no composition needs, on QEMU and register models (M5): ticked items

The ticked items of [phase 13f](../phase-13f-peripheral-drivers.md), an open phase,
moved here on 2026-12-14 (plan/rules.md, "What a tick claims"), each with its
original text, in its original order, under the phase file's headings. The
phase file keeps a one-line stub for each. An "Under:" line names an open
parent that stayed in the phase file; an unticked sub-item of a ticked item
stayed there too, under its stub.

## Carried from 13b

- [x] Waits that still spin while the executor's timer heap is full: moot (2026-12-13).
      The executor's timer heap is intrusive and arming cannot fail (decision 0093,
      proposed), so no wait can be refused and no loop can turn a refusal into a spin;
      there is no full heap for a twin to hold. `io::backoff_until`, `wait_timer_room`,
      `heap_filler`, the `_exhausted_timer_heap` twin rows and the heap-full tests went
      with it. What stays from this item's work: `examples/multiqueue-echo`'s loop moved
      into `echo.hpp` with a hosted test (`mq_echo_test`, the pool-empty wait paced once
      a millisecond with 300 other timers armed), the async-io README's table of every
      `pause_until` caller, and the virtio twin's check that DHCP renews at most twice
      across the two-minute shortage in `m1_sim_exhausted_*` (a refused T1 wait once
      renewed 2.3 million times there).
- Under: QEMU 11 in CI: the GitHub workflows (`ci.yml`, `scheduled.yml`) run... (open)
      - [x] The I²C controller check: `kernel_bus_raspi3b_qemu` drives QEMU 11.1.4's
            `bcm2835_i2c` (BSC1, `at24c-eeprom` on `i2c-bus.1`) through `hal/bcm2835`'s
            `bsc` driver (decision 0094).

## BCM2837 on QEMU `raspi3b`

- Under: GPIO, pin mux and pads: (open)
      - [x] The portable GPIO concept library, `libraries/platform/gpio` (decision 0088,
            proposed, 2026-12-13). It has static and run-time pin indexes. Over
            `regs::fixed_mmio_bus`, a static pin's write is one store of a constant
            (`gpio_asm_check`). It also provides claims, digital input, output and toggle
            concepts, pin mux and pad concepts, and `mmio_pin` for set/clear/level
            layouts. Edge interrupts are an awaitable that holds only intrusive links
            across `co_await`. A simulated bank with faults passes the contract suite
            (`gpio_test`); the BCM2837 bank below is the no-OS implementation.
      - [x] The BCM2837 bank, `hal/bcm2835` `gpio.hpp` (decision 0092, proposed,
            2026-12-13). `gpio_bank<B, Edges>` is the no-OS implementation. It passes
            the contract suite with static and run-time pins against a register model
            (`bcm2835_gpio_test`; GPPUD's timing and write-1-to-clear are checked). In
            the AArch64 code, `take_gpio<17>()`'s write is one `str` of `#0x20000` at
            `[base, #28]` (`bcm2835_gpio_asm_check`). Pin mux and the pull are per pin;
            the pad groups are `pads<B>`. Edges are a template flag. The pin is not a
            `toggle_output`, because the block has no toggle register. It runs on QEMU
            raspi3b (`kernel_soc_raspi3b_qemu`: pins 17 and 27 driven and read back,
            ALT0, a pull). Edges, pulls and pads are checked on the register model
            only (QEMU models none of them), and on the silicon in phase 15.
- Under: Clocks (CPRMAN, or the mailbox where the firmware owns a clock); power... (open)
      - [x] `cprman.hpp` (decision 0092): PLL and channel rates are read; the ARM's
            generators are programmed with the manual's sequence (bounded BUSY wait,
            ENAB alone, the password). The firmware's clocks and power domains go
            through `firmware.hpp` (`set_clock_rate`, `clock_state`,
            `set_power_domain`, `power_state`, `power_timing`), refused on a wrong id,
            a missing device or a state not reached. Tested against a CPRMAN model at
            QEMU's reset values (`bcm2835_soc_test`) and a firmware model
            (`bcm2835_firmware_test`). On QEMU raspi3b: the UART's rate agrees with
            the tree, and GP0 is programmed, reprogrammed and stopped. QEMU's
            SET_CLOCK_RATE echoes without effect and it answers no GET_POWER_STATE or
            timing, so those are checked on the firmware model only.
- Under: Thermal sensor, and the firmware's throttling state. (open)
      - [x] `thermal.hpp`, plus `temperature`, `max_temperature` and
            `throttled(clear)` with the sticky bits (decision 0092). Tested on the
            models. On QEMU raspi3b the sensor reads 20.178 °C (QEMU's fixed reading
            under Linux's coefficients) and the firmware reads 25 °C, limit 99 °C,
            throttled 0. QEMU's sensor and throttling are constants, so changing
            readings are checked on the models only.
- Under: OTP and the board revision code: board and SoC detection, checked... (open)
      - [x] `revision.hpp` (decision 0092): new- and old-style codes, the
            compatibles, MIDR part, and `check_board`. The board and SoC are checked
            against the tree and MIDR on QEMU raspi3b. The web app refuses another SoC
            and reports another board (`rpi_3b_no_function_qemu`: the board it was
            built for; `rpi_zero_2w_no_function_qemu`: another board with its SoC).
            The customer OTP rows come through the firmware.
            - Moved out (Claude, 2026-12-13, under the owner's delegation; now 13k's
              item 23, written there and run in phase 15): the raw OTP registers. They have no public description, QEMU stubs every
              one, and the firmware owns the block, so a model would only restate a
              guess (M5 condition 3: only what needs a board). Board and SoC detection
              stays here, through the documented mailbox channel.
- Under: BCM DMA engine (the legacy channels), with DMA tests against cache... (open)
      - [x] `dma.hpp` (decision 0094): `dma_channel`, copies and DREQ-paced peripheral
            transfers, chained control blocks (lite channels' 65532 bytes, or
            `max_block_bytes`), the firmware's channels refused by the tree's mask,
            a bound, cancel and abandon with the bytes moved. `bcm2835_dma_test` runs it
            against `dma_model.hpp` (the engine and a cache model of a non-coherent
            SoC) through `machine::linear_dma_domain`: the copy arrives through a
            non-coherent domain (the control blocks and source cleaned, a dirty
            destination line not written back over the engine's bytes, the destination
            invalidated after), a coherent domain maintains nothing, a domain that
            maintains nothing is caught. On QEMU raspi3b (`kernel_bus_raspi3b_qemu`):
            a copy and a chain of three blocks through the tree's dma-ranges. QEMU has
            no DREQ pacing, lite channels or pause: the model covers them.
- Under: Framebuffer through the mailbox, with the property channel's... (open)
      - [x] `framebuffer.hpp` (decision 0092): the framebuffer is allocated in one
            message and accepted only as asked, then released on any check failure.
            Blank, pan and palette are supported. Every refusal is tested against the
            firmware model, and `bcm2835_firmware_fuzz` fuzzes the answer. On QEMU
            raspi3b a 640x480 framebuffer is drawn in four colours, and the harness
            checks it in a screendump (`qemu_run.py --screendump-after`, `--pixel`).
            QEMU has no palette mode, so the palette is checked on the model only.
- Under: BCM SPI, AUX SPI, BSC I²C, PCM and I²S, PWM and GPCLK. QEMU 9 and later... (open)
      - [x] The portable concept libraries landed (decision 0088, proposed, 2026-12-13),
            each with a simulated controller with fault injection that passes its
            contract suite:
            - `libraries/platform/spi`: mode, bit order, word size, duplex, chip-select
              polarity and timing (`spi_test`).
            - `libraries/platform/i2c`: 7- and 10-bit addresses, repeated START, and
              errors for NACK of address and data, arbitration loss, clock-stretch
              timeout and a stuck bus (`i2c_test`).
            - `libraries/platform/i2s`: back-to-back streams with underrun and overrun
              reported, I²S, justified and DSP/TDM formats, and stop (`i2s_test`).
            - `libraries/platform/pwm`: waveforms applied at period boundaries,
              supersede, and cancel restoring the old waveform (`pwm_test`).

            The in-flight operation owns the lease (async-io op slots). Waits are
            bounded, and completions come from `poll()`.
      - [x] BSC I²C, SPI0 and AUX SPI (decision 0094, `hal/bcm2835`): `bsc.hpp`,
            `spi0.hpp`, `aux_spi.hpp`, polled with a bound per transaction, and
            `pins.hpp` (the blocks' pin groups). Each passes its concept's contract
            suite against a register model from the manual and its errata
            (`bsc_model.hpp`, `spi0_model.hpp`, `aux_spi_model.hpp`), plus what the
            suite does not reach (the BSC's repeated START queued in time, too late, and
            after the STOP; NACK attribution across segments; dividers, DEL and CLKT;
            SPI chip-select polarity and idle time; AUX SPI's TXHOLD, 24-bit words and
            AUX_ENABLES). BSC1 runs on QEMU 11.1.4 raspi3b with `at24c-eeprom`
            (`kernel_bus_raspi3b_qemu`); QEMU makes every repeated START a STOP and
            START, so the bus shape is checked on the model only.

## Portable buses and protocols

- Under: Generic PCIe enumeration on `virt` with root ports and bridges... (open)
  - [x] The PCIe link state in the board validation image (`kernel_validate`: every
        function enumerated and the link of each PCIe port listed,
        `kernel_validate_virt_qemu` with two root ports), with the result in
        `design/hardware/qemu-boards.md` (moved from 13b's validation item on
        2026-12-13).

## RP1 against register models (Pi 5)

- [x] RP1 endpoint layer, against a simulated RP1 on the simulated PCIe bus:
      - its BARs, and its sub-devices given out through the resource model;
      - interrupt aggregation into MSI;
      - its resets and clocks.

      `hal/rp1` (decision 0097): `identify`, `map_bars`, `chip::claim` handing each block
      out once as a `peripheral` (registers, 2.4's aliases, clock, system address,
      sources), one MSI-X vector per source routed to a platform line with IACK for level
      sources, polled without MSI-X, whole-chip reset through `stop`, the root port's
      secondary bus reset and `firmware_wait`; `pll_lock` (bounded, old setting restored
      on timeout) and the generator functions. The simulated RP1
      (`vtr/rp1/testing/rp1_model.hpp`) is the framework the other RP1 blocks' models
      attach to. `rp1_test` (49 cases), `rp1_fuzz`, `tests/mutations.json`.
- [x] RP1 GPIO, pin mux and pads.

      `hal/rp1`'s `gpio.hpp` (decision 0088's concepts over decision 0097's blocks):
      `claim_gpio` takes IO_BANK0, SYS_RIO0 and PADS_BANK0 together; `gpio_bank` gives
      bank 0's 28 pins once (static and run-time), RIO outputs set, cleared and toggled
      through 2.4's aliases in one store (`rp1_gpio_asm_check`), Table 4's functions per
      pin with its empty cells refused, every pad field and the overrides, VOLTAGE_SELECT
      from the composition; edge and level interrupts per pin through IO_BANK0's MSI-X
      vector with IACK (or polled), a level wait's interrupt on only while it waits. The
      register model (`tests/gpio_model.hpp`) marks what rests on Linux's behaviour.
      `rp1_gpio_test` (27 cases: the GPIO contract with static pins polled and run-time
      pins over MSI-X, and 25 more), `rp1_gpio_asm_check`, `rp1_gpio_fuzz`, two cases in
      `rp1_bench`, 36 mutations in `tests/mutations.json`.
- [x] RP1 DesignWare SSI (SPI) and DesignWare I²C.

      A new `hal/designware` (decision 0098): DW_apb_i2c and DW_apb_ssi as decision 0088's
      I²C and SPI controllers over any `regs::bus`, bounded in time. I²C: 7-bit, standard,
      fast and fast-plus rates, NAK on the address and on data (bytes moved from
      TX_FLUSH_CNT), arbitration loss, a bounded stretch, a stalled block, the bus clear
      (nine pulses and a STOP) through recovery lines. SPI: modes 0 to 3, 4 to 32-bit words,
      native selects for one FIFO burst, GPIO selects past the FIFO with setup, hold and
      idle times; polled or by interrupt. Register models, virtual clock and drive loop in
      `testing/`. `hal/rp1`'s `i2c_block`, `spi_block`, `i2c_gpio_lines` (bus clear through
      bank 0's overrides) and `spi_gpio_selects`; SPI4 and SPI7 refused. `rp2350` takes its
      DW_apb_i2c map and SCL counts from it. Tests: `designware_i2c_test` (19),
      `designware_ssi_test` (16), `rp1_i2c_test` (8), `rp1_spi_test` (9): both contracts
      against both models, polled and by interrupt or MSI; `designware_fuzz` with seeds;
      mutations in `hal/designware/tests/mutations.json` and `hal/rp1/tests/mutations.json`.
      - [x] The two copies of the submission queue extracted to async-io's
            `vtr/io/op_queue.hpp` (`io::op_queue`), which both already used through
            `op_table`; tested by `async_io_test` ("an op queue keeps submission order"),
            three mutations in its `tests/mutations.json`.
- [x] RP1 PWM, I²S, clock outputs, and the ADC with its temperature sensor.

      `hal/rp1`: `pwm.hpp` (the PWM blocks as decision 0088's PWM controller, trailing-edge
      mode, polarity and enables), `gpclk.hpp` (`clock_output`: the GPCLK outputs on the
      clock tree's 16.16 dividers, Table 4's pins), `adc.hpp` (the ADC and its temperature
      sensor as decision 0099's ADC controller: one-shot reads, paced captures through the
      FIFO with lost samples reported, the sensor's reading in millicelsius) and `i2s.hpp`
      (`i2s_block`: I2S0 in the controller role, I2S1 and I2S2 as targets, clk_i2s from the
      clock tree; `i2s_pin_function`). A new `libraries/platform/adc` (decision 0099): the
      ADC concept, a simulated converter and the contract suite. `hal/designware` 0.2.0:
      DW_apb_i2s as decision 0088's I²S controller (I²S format, stereo, 16, 24 and 32-bit
      samples, both roles, by interrupt or poll, underrun and overrun reported as
      `discontinuity` and counted, every wait bounded) with its register model in
      `testing/`. async-io's `io::op_queue` replaces designware's and bcm2835's copies.
      Tests: `rp1_pwm_test` (17), `rp1_adc_test` (14), `rp1_i2s_test` (7), `adc_test` (8),
      `designware_i2s_test` (21), GPCLK in `rp1_test`; `rp1_adc_fuzz` and `designware_fuzz`
      with seeds; mutations in the `tests/mutations.json` of rp1, designware, adc and
      async-io, all killed.
- [x] RP1 DMA controller.

      `hal/designware` 0.3.0: DW_axi_dmac (`axi_dmac.hpp`: channels claimed with their
      linked-list items, memory to memory and handshake-paced peripheral transfers, chains
      split at `max_block_items`, completion by interrupt or poll, errors and a dropped
      link as `fault`, a bounded stop with the abort fallback, a wedged channel kept out of
      use, generation-checked tickets, decision 0095's barriers), `axi_dma_queue.hpp` (a
      lease queue on one channel with a bound and cancel, a wedged channel's leases kept),
      and the SPI controller's DMA path (`ssi_dma` concept, `ssi_axi_dma`: DMACR, DMATDLR,
      DMARDLR, the FIFO filled before SER, a native select carrying any length); the
      register model `axi_dmac_model`, the SSI model's DMA registers and handshakes,
      `lockstep`. `hal/rp1` 0.5.0: `dma.hpp` (`dma_block`, `sram_domain` over BAR2 at the
      SRAM's system address, the DREQ table, `ssi_dma_for`), `spi_block`'s DMA path, the
      model's `device_access`. DMA runs within RP1's SRAM: the translating `pci_dma`
      domain is not built. Tests: `designware_dma_test` (25), `designware_ssi_dma_test`
      (16), `rp1_dma_test` (6); DMA inputs in `designware_fuzz` with seeds; mutations in
      both components' `tests/mutations.json`, all killed.
