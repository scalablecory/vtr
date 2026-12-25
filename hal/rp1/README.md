# rp1

Status: experimental (0.5.0). Decisions 0097, 0088, 0095 and 0098.

Names: target `vtr::rp1`, include `<vtr/rp1/...>`, namespace `vtr::rp1`.

The Raspberry Pi RP1 (the Pi 5's I/O chip) as the host sees it over PCIe: the endpoint
layer every RP1 block driver takes its resources from. It identifies the function, maps
its BARs, hands each block out once with its registers, clock and interrupt sources,
routes those sources' MSI-X vectors to platform lines with RP1's acknowledge scheme,
recovers the chip after a reset, and programs its PLLs and clock generators. It also drives
GPIO bank 0 (the 40-pin header's 28 pins), the PWM blocks, the clock outputs and the ADC,
and attaches the I²C, SPI, I²S and DMA blocks to `hal/designware`'s controllers. USB and
Ethernet are their own drivers, and it ships the simulated RP1 those drivers' tests run on.
Only that model has run it: QEMU has no Pi 5, and no platform here starts on the board.
[USAGE.md](USAGE.md) shows it in use.

- Identification: vendor, device, revision C0, CHIP_ID, and RP1's firmware having run.
- BAR1 (the blocks), BAR2 (the shared SRAM) and the MSI-X table mapped through the host
  bridge's windows.
- Blocks claimed once as move-only handles; 2.4's XOR, set and clear aliases where a block
  has them; each block's RP1 system address for DMA.
- One MSI-X vector per source, routed to any platform line (several may share one); level
  sources masked when they fire and re-armed by an acknowledge, edge sources not.
- Polled operation when no MSI-X table or message is available.
- Whole-chip reset recovery: stop, secondary bus reset, a bounded wait for the firmware.
- PLLs reprogrammed with a bounded lock wait that restores the old setting on timeout;
  generator dividers, sources and enables.
- GPIO bank 0 (decision 0088's concepts): pins claimed once, RIO outputs set, cleared and
  toggled in one store, inputs; Table 4's functions per pin with the empty cells refused;
  every pad field and the overrides; edge and level interrupts per pin through IO_BANK0's
  MSI-X vector with IACK, or polled.
- I²C0 to I²C6 (3.5) as decision 0088's I²C controller at clk_sys: standard and fast mode,
  NAKs, arbitration, a bounded stretch, and the bus clear through bank 0's pad overrides.
- SPI0 to SPI3, SPI5, SPI6 and SPI8 (3.6) as its SPI controller: modes 0 to 3, the
  instance's own chip selects for one FIFO burst (any length over DMA), GPIO chip selects
  for anything longer; the slave-only SPI4 and SPI7 refused.
- The DMA controller (DW_axi_dmac, 8 channels) on designware's driver, moving data within
  RP1's SRAM (BAR2) and between it and a block, paced by the block's handshake (the DREQ
  table); SPI over two of its channels.
- PWM0 and PWM1 (3.4) as decision 0088's PWM controller at clk_pwm: trailing-edge
  channels, normal or inverted, whose period and duty change at a counter overflow; a stop
  and a polarity change through the inactive level; bounded waits on SET_UPDATE and the
  overflow; by the RELOAD interrupt or polled.
- GPCLK0 to GPCLK5: a generator divided to the nearest 16.16 ratio of its parent, the pad
  output enabled only once it runs and disabled before it changes; a parent PLL without
  LOCK refused.
- The ADC (decision 0099's ADC controller) at clk_adc: one conversion or a capture paced
  by DIV, every sample taken from the FIFO by its interrupt or a bounded poll (never by
  polling CS), lost samples reported, a conversion in flight kept out of the next
  operation; the temperature sensor as input 4 with RP2040 4.9.5's formula.
- I2S0 to I2S2 (3.7) as decision 0088's I²S controller with clk_i2s as the bit clock: I2S0
  in the controller role, I2S1 and I2S2 in the target role; Table 4's pins for I2S0 and
  I2S1 (GPIO 18 to 27).

API: `vtr/rp1/rp1.hpp` (`identify`, `map_bars`, `chip<W>`, `peripheral<W>`,
`firmware_wait`, `wait_for_firmware`), `vtr/rp1/blocks.hpp` (`block_id`, `info`,
`clock_id`, the identity constants), `vtr/rp1/clocks.hpp` (`pll_lock`, `read_pll`,
`set_divider`, `set_generator`, `read_generator`), `vtr/rp1/gpio.hpp` (`claim_gpio`,
`gpio_bank<W, Edges>`, `gpio_function`, `has_function`, `pad_settings`, `pin_overrides`,
`bank_voltage`), `vtr/rp1/i2c.hpp` (`i2c_block`, `i2c_gpio_lines`, `is_i2c`),
`vtr/rp1/spi.hpp` (`spi_block`, `spi_gpio_selects`, `native_selects`),
`vtr/rp1/pwm.hpp` (`pwm_block`, `pwm_config`, `pwm_pin_function`),
`vtr/rp1/gpclk.hpp` (`clock_output`, `gpclk_source`, `gpclk_divider`,
`gpclk_pin_function`), `vtr/rp1/adc.hpp` (`adc_block`, `adc_config`,
`adc_temperature_millicelsius`), `vtr/rp1/i2s.hpp` (`i2s_block`, `i2s_pin_function`,
`is_i2s`), `vtr/rp1/dma.hpp` (`dma_block`, `sram_domain`, `dreq`, `spi_dreq`, `i2s_dreq`,
`ssi_dma_for`), `vtr/rp1/testing/rp1_model.hpp` (`testing::rp1_model`).

```cpp
const auto info = rp1::identify(dev);                       // after pci::assign
auto bars = rp1::map_bars(*info, platform::pci_bridge(), platform::map_mmio);
rp1::chip<rp1::mmio_window<>> chip;
chip.start(dev, *info, *bars);
auto i2c = chip.claim(rp1::block_id::i2c0);                 // once; in_use after
i2c->route(0, platform::interrupt_lines{}, line);            // MSI-X vector 7 -> line
// the I²C driver runs over i2c->registers() at i2c->clock_hz(); after its poll():
i2c->acknowledge(0);
```

```cpp
auto blocks = rp1::claim_gpio(chip);                         // IO_BANK0, SYS_RIO0, PADS_BANK0
rp1::gpio_bank<rp1::mmio_window<>, true> bank(std::move(*blocks), rp1::bank_voltage::v3_3);
bank.route(platform::interrupt_lines{}, line);               // or leave it polled
auto led = bank.take_output<17>(false);
auto button = bank.take_input(4, gpio::pull::up);
button->arm(gpio::edge::falling);                            // co_await button->wait_edge()
```

```cpp
bank.select(2, i2c1_sda_fn); bank.select(3, i2c1_scl_fn);  // Table 4; pads pulled up
auto lines = rp1::i2c_gpio_lines<rp1::mmio_window<>, true>::take(bank, 3, 2);
rp1::i2c_block<rp1::mmio_window<>, Clock, decltype(lines)::value_type> i2c1(
    std::move(*chip.claim(rp1::block_id::i2c1)), clock, {.max_hz = 400'000}, std::move(*lines));
i2c1.route(platform::interrupt_lines{}, line);               // vector 8; poll() acknowledges
if (!i2c1.start())
  return false;
auto sensor = i2c1.attach({i2c::address::seven(0x48), 400'000});
```

```cpp
bank.select(12, *rp1::pwm_pin_function(12, 0));             // PWM0 channel 0, Table 4 a0
rp1::pwm_block<rp1::mmio_window<>, Clock> pwm0(std::move(*chip.claim(rp1::block_id::pwm0)),
                                               clock, {.interrupts = true});
pwm0.route(platform::interrupt_lines{}, line);               // vector 5; poll() acknowledges
if (!pwm0.start())
  return false;
auto fan = pwm0.attach(0);                                   // co_await fan->apply({40'000, ...})

rp1::clock_output<rp1::mmio_window<>> mclk(*clocks_main, 0);  // GPCLK0, on GPIO 4 a0
mclk.start({.src = 1, .auxsrc = n, .parent_hz = audio_pll_hz}, 12'288'000, pll_audio->registers());

chip.set_clock_hz(rp1::clock_id::adc, clk_adc_hz);           // its default is not public
rp1::adc_block<rp1::mmio_window<>, Clock> adc(std::move(*chip.claim(rp1::block_id::adc)),
                                              clock, {.interrupts = true});
adc.route(platform::interrupt_lines{}, line);                // vector 52
if (!adc.start())
  return false;
auto sensor = adc.attach(rp1::adc_temperature_input);       // co_await sensor->read()

chip.set_clock_hz(rp1::clock_id::i2s, 1'536'000);            // clk_i2s, programmed: 48 kHz x 32
for (std::uint32_t pin = 18; pin <= 21; ++pin)               // SCLK, WS, SDI0, SDO0
  bank.select(pin, *rp1::i2s_pin_function(pin, 0));          // I2S0, Table 4 a2
rp1::i2s_block<rp1::mmio_window<>, Clock> i2s0(std::move(*chip.claim(rp1::block_id::i2s0)),
                                               clock, {.interrupts = true});
i2s0.route(platform::interrupt_lines{}, line);               // vector 14
if (!i2s0.start())
  return false;
auto port = i2s0.open({});                                   // co_await port->write(lease)
```

```cpp
rp1::sram_domain sram(bar2);                 // std::span<std::byte> over BAR2, non-cacheable
rp1::dma_block<rp1::mmio_window<>> dma(std::move(*chip.claim(rp1::block_id::dma)), sram,
                                       {.interrupts = true});
dma.route(platform::interrupt_lines{}, line);                // vector 40; acknowledge() after polls
if (!dma.start())
  return false;
auto tx = dma.claim(0, tx_items), rx = dma.claim(1, rx_items);  // items in the SRAM
auto spi0 = chip.claim(rp1::block_id::spi0);
auto cfg = rp1::ssi_dma_for(*spi0, scratch);                 // DR, DREQs 0x0d and 0x0c
rp1::spi_block<rp1::mmio_window<>, Clock, designware::no_gpio_selects,
               designware::ssi_axi_dma<decltype(dma)::controller_type>>
    spi(std::move(*spi0), clock, {.native_selects = 1, .interrupts = true}, {},
        {std::move(*tx), std::move(*rx), *cfg});              // leases in the SRAM
```

Examples: `examples/rp1_quiz.cpp` (bring-up on the simulated bus, then two buttons and two
lamps, polled), `examples/rp1_quiz_pi5.cpp` (the same for a board, compiled only) and
`examples/rp1_lost.cpp` (a pin that is taken, a chip that is lost).

Standards: Raspberry Pi, *RP1 Peripherals*, build 2023-11-07 (b9b6f74), release 1.1:
2.2 (Table 1), 2.3.1 (Table 2), 2.4, 2.5, 3.1 (Tables 4 to 21), 3.3, 3.5, 3.6, 3.7, 6, 6.1
(Tables 86 to 91), 6.2. RP2040 datasheet 2.17 and 2.18 for the clock generator and PLL design the
RP1's follows. PCI Express Base 6.0 7.7.2 (MSI-X).

Untrusted input: RP1's configuration space and BAR registers (IDs, BAR sizes, the MSI-X
capability, CHIP_ID, INTSTAT, a PLL's status), fuzzed by `rp1_fuzz`; the GPIO registers
(PCIE_INTS, STATUS, the pads, CTRL, RIO_IN), fuzzed by `rp1_gpio_fuzz`; the I²C, SPI and
I²S blocks' status registers and the DMA controller's registers and written-back items,
fuzzed by `designware_fuzz` (their parser is designware's); the
ADC's CS, FCS and FIFO entries, fuzzed by `rp1_adc_fuzz`.
Footprint gate: `rp1_footprint`.

## Files
- `include/vtr/rp1/rp1.hpp`: the bring-up, `chip`, `peripheral`, `firmware_wait`, errors,
  PCIE_CFG's and SYSINFO's registers, `mmio_window`.
- `include/vtr/rp1/detail/chip.hpp`: their template bodies.
- `include/vtr/rp1/blocks.hpp`: the identity, Table 2's blocks with their sources and
  clocks, the default clock rates.
- `include/vtr/rp1/clocks.hpp`: the PLL and generator registers, `pll_lock`, the
  generator functions.
- `include/vtr/rp1/testing/rp1_model.hpp`: the simulated RP1 on
  `pci::testing::sim_config`: configuration space, the BAR dispatcher with 2.4's aliases,
  the MSI-X table and PBA, the SRAM, the link-down switch, and the device-side access
  RP1's own DMA makes by system address.
- `include/vtr/rp1/testing/block_models.hpp`: `block_device` (what a later block model
  implements), `sim_block` (a `regs::sim_space` as a block), and the SYSINFO, PCIE_CFG,
  CLOCKS_MAIN and PLL models.
- `include/vtr/rp1/gpio.hpp`: GPIO bank 0's registers, Table 4, the pad and override
  types, `gpio_blocks`, `gpio_bank` and its pins and level waits.
- `include/vtr/rp1/detail/gpio.hpp`: their template bodies.
- `include/vtr/rp1/i2c.hpp`: `i2c_block` (a claimed I²C block on designware's controller)
  and `i2c_gpio_lines` (the bus clear through bank 0's overrides).
- `include/vtr/rp1/spi.hpp`: `spi_block`, `spi_gpio_selects` and 3.6.1's chip-select
  counts.
- `include/vtr/rp1/pwm.hpp`: PWM's registers, Table 4's PWM cells, `pwm_config` and
  `pwm_block` with its channels.
- `include/vtr/rp1/detail/pwm.hpp`: `pwm_block`'s template bodies.
- `include/vtr/rp1/gpclk.hpp`: GPCLK_OE_CTRL, the divider, Table 4's GPCLK cells and
  `clock_output`.
- `include/vtr/rp1/adc.hpp`: the ADC's registers (the RP2040's layout), the temperature
  conversion, `adc_config` and `adc_block` with its channels.
- `include/vtr/rp1/detail/adc.hpp`: `adc_block`'s template bodies.
- `include/vtr/rp1/i2s.hpp`: `i2s_block` (a claimed I²S block on designware's controller,
  clocked by clk_i2s) and Table 4's I²S cells.
- `include/vtr/rp1/dma.hpp`: `dma_block` (the DMA block on designware's DW_axi_dmac), the
  SRAM domain, the DREQ table, an SPI block's DMA configuration.
- `tests/fixture.hpp`: a root port with the model below it, assigned from bus address 0.
- `tests/designware_rig.hpp`: a designware register model as an RP1 block, and the drive
  loop's views that poll on MSIs.
- `tests/gpio_model.hpp`: IO_BANK0, SYS_RIO0 and PADS_BANK0's register model (its header
  says which parts rest on the datasheet and which on Linux's behaviour).
- `tests/gpio_rig.hpp`: the fixture brought up, the GPIO model attached, a bank built.
- `tests/pwm_model.hpp`: PWM's register model: counters on clk_pwm, SET_UPDATE's latch,
  the shadow RANGE and DUTY loaded at an overflow, the period log (its header says what
  rests on the datasheet).
- `tests/adc_model.hpp`: the ADC's register model: an ideal 12-bit converter, one-shot
  and free-running conversions, the FIFO with OVER and UNDER, ERR and stall faults.
- `tests/rp1_gpio_asm_check.py`, `tests/rp1_gpio_asm_probe.cpp`: the AArch64 code of a
  static pin's accesses (one store each).
- `fuzz/rp1_gpio_seeds.py`: writes `fuzz/rp1_gpio_corpus/`.
- `fuzz/rp1_adc_seeds.py`: writes `fuzz/rp1_adc_corpus/`.
- `tests/mutations.json`: the mutations the component's tests kill.

### For the RP1 block drivers
A block driver is written against 0088's concept for its bus and constructed from a
`peripheral<W>` (keeping it, so the block stays claimed): `registers()` is its
`regs::bus`, `atomic(alias)` its aliases, `clock_hz()` its interface clock,
`system_address()` the address RP1's DMA uses for it, `route`, `acknowledge` and
`pending` its interrupt. Its tests build `tests/fixture.hpp`'s shape, attach the block's
model (a `block_device`) with `rp1_model::attach`, and raise its source with
`rp1_model::set_source`.

## Ownership, interrupts, allocation
Nothing is allocated. The chip holds the windows it was started with; a peripheral holds a
pointer to its chip, which must outlive it and is neither copied nor moved. Destroying a
peripheral masks its routed vectors and frees its block. The platform's interrupt handler
only raises its line (`exec::interrupt_source`); the block driver's `poll()` then reads
its block and calls `acknowledge`. The chip and its peripherals are used from one core.

A `gpio_bank` keeps its three blocks claimed and points at its chip; its pins point at the
bank, which is neither copied nor moved and must outlive them. Destroying a pin disarms it,
ends a level wait on it with `disarmed`, and stops RIO driving it; its function and pad
stay. The bank's `poll()` (an `io::event_source`) delivers edges and level waits and then
acknowledges IO_BANK0's vector; completions come from it, never from the handler.

An `i2c_block` or `spi_block` keeps its block claimed and holds designware's controller
over its registers; it is neither copied nor moved (its devices point at it), and the chip
and the clock must outlive it. Its `poll()` steps the controller and then acknowledges the
block's vector. Transfers own their leases as designware's README says. `i2c_gpio_lines`
and `spi_gpio_selects` keep their pins claimed; the bank must outlive them.

A `pwm_block` keeps its block claimed; it is neither copied nor moved (its channels point
at it), and the chip and the clock must outlive it. Its `poll()` decides the applies
(decision 0088's update slot), writes the registers and acknowledges the block's vector;
destroying a channel leaves its output as it is. A `clock_output` holds CLOCKS_MAIN's
windows (the peripheral it was built from must outlive it) and leaves the output running
when destroyed. An `adc_block` keeps its block claimed and is neither copied nor moved;
a capture owns its lease until its terminal completion (decision 0099), and poll()
appends the FIFO's entries to it. An `i2s_block` keeps its block claimed and holds
designware's I²S controller; it is neither copied nor moved (its port points at it), and
the chip and the clock must outlive it; streams own their leases as designware's README
says.

A `dma_block` keeps the DMA block claimed and holds designware's DW_axi_dmac over its
registers and a copy of its `sram_domain`; it is neither copied nor moved (its channels
point at it), and the chip and the SRAM mapping must outlive it, as must the block over
every channel it hands out. Transfers own their leases as designware's README says
("DMA"). Its source wakes whoever polls the channels (an `axi_dma_queue`, an `spi_block`
with a DMA path); `acknowledge()` follows their polls. Every buffer and every channel's
items lie in the SRAM: `sram_domain` refuses anything else as `unaddressable`.

### Errors
Every operation returns `rp1::result` (decision 0096 item 4 until 13j's E8). Outcomes
(class 2): `not_rp1` from `identify` (another function), `no_msi` and `no_vector` from
`route` (the caller polls instead). Failures (class 6): `unsupported`,
`firmware_not_running`, `bar_unassigned`, `map_failed`, `device_gone` (a register read all
ones), `not_started`, `busy`, `in_use`, `invalid_argument`, `timeout`. A refused `start`,
`claim` or `route` changes nothing the caller can see; `pll_lock`'s timeout leaves the old
setting programmed. The GPIO bank answers with `gpio::error` (decision 0088):
`invalid_argument` (a pin past 27, a value that is no FUNCSEL), `unsupported` (an empty
cell of Table 4, a drive strength the pads lack), `in_use`, `busy` (a second level
waiter), `canceled`, `disarmed`, `not_armed`, and `fault` when a pad, CTRL or RIO_IN reads
all ones; a refused request writes nothing. The I²C and SPI blocks answer with
`i2c::error` and `spi::error` (designware's README, "Errors"); `start` is
`invalid_argument` for a block that is not I²C or for more native selects than the SPI
instance has, `unsupported` for SPI4, SPI7 or a block that is not SPI, all before any
access. The PWM blocks answer with `pwm::error`: `start` is `invalid_argument` for a block
that is not PWM or a bad config, `unsupported` for an unknown clk_pwm, `fault` for
GLOBAL_CTRL reading all ones, `in_use` with channels bound; an apply fails with `timeout`
past its bound (the waveform in effect written again, a start's CHANn_EN cleared) and
`fault` for a register reading all ones. `clock_output::start` is `invalid_argument` (an
output past GPCLK5, a block without aliases, a divider or source out of its fields) and
`not_started` (a parent PLL without LOCK) before any write, `device_gone` when CLOCKS_MAIN
or the PLL reads all ones or the generator does not take the setting (the output left
off). The ADC answers with `adc::error`: `start` is `invalid_argument` (another block, a
bad config) and `unsupported` (clk_adc unknown or below 96 kHz) before any access, `in_use`
with a read or a capture queued or running, which goes on undisturbed, `fault` for CS
reading all ones; a capture rate is `unsupported` faster than one conversion or
slower than DIV reaches; an operation fails with `conversion` (an entry's ERR), `timeout`
past its bound and `fault` for a register reading all ones, START_MANY cleared in each
case. The I²S blocks answer with `i2s::error` (designware's README, "Errors"); `start` is
`invalid_argument` for a block that is not I²S, and `start` and `open` are `unsupported`
while clk_i2s is unknown, before any access. The DMA block answers with designware's
`dma_error` (designware's README, "Errors"); `start` is `unsupported` for a block that is
not the DMA controller, before any access.

A `start` may be called again on every block. While something runs (a transfer, a bound PWM
channel, an open I²S port, a claimed DMA channel) it is refused as `in_use` (`busy` for
DMA) and touches nothing. The ADC and the PWM block are not started after any other
refusal: what is still bound fails with `fault` at once.

## Limits and frames
- 88 blocks in BAR1 plus the SRAM; 61 sources; 64 MSIX_CFG registers. A platform line is
  below 255.
- `firmware_wait`: 1 s by default, polled every 1 ms. `pll_lock`: 100 ms, polled every
  10 us. Both are steppers (no blocking) with blocking forms for boot.
- GPIO: 28 pins (bank 0); one edge waiter and one level waiter per pin. A bank without
  edges is its blocks, three windows and 4 bytes of claims; with them, 28 edge latches and
  the pointer to the level waiters' list more. A poll while anything is armed reads
  PCIE_INTS, one STATUS per flagged pin (two when the pin is armed for both kinds and
  showed one), and posts the acknowledge (each read a PCIe round trip, 3.3.1.1); an idle
  bank's poll touches no register. `present()` and a pin's `level()` are one read each.
- PWM: 4 channels a block; periods of 2 to 2^32 - 1 counts of clk_pwm (at its 50 MHz default,
  40 ns to 85.9 s, held to 0088's 4.29 s); SET_UPDATE waited for 1 ms, polled every 10 us;
  an overflow waited for twice the old period plus 2 ms. A poll reads INTR only while a
  channel waits for an overflow and GLOBAL_CTRL only while one waits for SET_UPDATE; an
  idle block's poll touches no register but the acknowledge.
- GPCLK: 6 outputs; dividers 1.0 to 65535.99998 in 16.16.
- ADC: 5 inputs, one operation at a time, 4 queued; captures at clk_adc / 96 (500 kS/s at
  48 MHz) down to clk_adc / 65537; a read bounded by 1 ms, a capture by twice its
  periods plus 1 ms; a polled capture looks at the FIFO every two periods.
- I²S: designware's limits; the bit clock is clk_i2s, so one rate of clk_i2s serves one
  frame rate and slot width (1.536 MHz: 48 kHz of 16-bit slots).
- DMA: designware's limits; 8 channels; everything it moves within the 64 KiB SRAM, the
  channels' items included (64 bytes an item).
- No coroutines of its own: the GPIO waits and PWM applies are awaiters in the caller's
  frame.

## Known hazards
- **Clock rates are what the composition says.** `peripheral::clock_hz` answers from the
  chip's table (the datasheet's and device tree's rates); after reprogramming a generator
  the composition must call `chip::set_clock_hz`, or drivers attached after compute
  dividers from the old rate. clk_dma, clk_i2s and clk_adc start unknown (0).
- **Several sources on one line** each cost their drivers a poll per MSI on that line.
- **A canceled PWM apply can still take effect.** From its first register write an apply is
  past withdrawing: it completes with its waveform (decision 0088), and a newer apply waits
  behind it. The result tells.
- **A pulse between STATUS's read and IRQRESET is lost.** IRQRESET clears both of a pin's
  edge latches (Table 8) and there is no per-bit write-one-to-clear. On a pin armed for
  both kinds the driver therefore reads STATUS again after it, and delivers an edge whose
  latch went but whose level stayed. An edge and the one back, both within that window
  (about one PCIe round trip), leave no trace. Edges are latched, not counted (decision
  0088); a protocol needing every edge uses PIO or PWM capture.
- **BAR2 must be mapped non-cacheable for DMA.** `sram_domain` says coherent and does no
  cache maintenance: a cacheable mapping of the SRAM would let the host read stale data
  the engine wrote, or the engine miss what the host wrote.
- **The bank voltage is the composition's word.** VOLTAGE_SELECT is written from
  `bank_voltage` at construction; 1.8 V thresholds on a 3.3 V supply may damage the chip
  (3.1.3).

### To verify on hardware
The model's readings that the datasheet does not settle (phase 15 on a Pi 5):
- PCI IDs 1de4:0001, revision 2 for C0, CHIP_ID 0x20001927 (C0) and 0x10001927 (B0).
- The MSI-X table's place and size (the model puts 64 entries in BAR0) and its PBA.
- BAR1 is 64 KiB or less until RP1's firmware has run, and the firmware sizes it again
  after a secondary bus reset (and how long that takes: the 1 s bound is a guess).
- The source numbering (`blocks.hpp`, from the Linux driver's bindings), which block owns
  MIPI0/1 and VIDEO_OUT, and that INTSTATH's bits 29 to 31 read 0 on a live link.
- IACK written with ENABLE in one store re-arms a vector masked by an earlier MSI.
- Which clock times each block 2.5 does not place (taken as clk_sys), and the default
  rates of clk_dma, clk_i2s and clk_adc.
- Every CLOCKS_MAIN and PLL offset and field in `clocks.hpp` (from the Linux driver's
  behaviour): FBDIV_INT's width, the PWR bits, PRIM's post dividers, SEC, DIV_FRAC in the
  top half, SEL one-hot, the SRC and AUXSRC parent indices; that the PLL locks within
  100 ms.
- That `exac` (0x4040_0000) lies outside a 4 MiB BAR1.
- That RP1 has no INTx (6 names MSI-X only) and no MSI capability.
- GPIO (the constants marked `unverified:` in `gpio.hpp`): SYS_RIO0's OUT at 0x00, OE at
  0x04 and the input at 0x08 (3.3 gives no offsets), and which of 0x08 and 0x0c is the
  synchronised input; that FUNCSEL a5 hands the pin's output and enable to RIO.
- That RIO_IN and the interrupts follow the pad's input before INOVER, and read 0 while
  IE is off (the model's reading of Figure 4).
- That IRQRESET written through the set alias clears both edge latches and only them, that
  a STATUS read after it sees them cleared, that STATUS's levels are at least as new as
  its edge latches, and that reserved bits of STATUS, PCIE_INTS and the pad registers read
  0 on a live link.
- That PCIE_INTS and PCIE_INTE (Tables 16 and 18) drive IO_BANK0's source 0, and that a
  level interrupt held there re-sends its MSI at IACK (3.1.2's note).
- Which pads reset with a pull-up ("varies", Table 21): the driver never relies on it.
- I²C and SPI: the readings designware lists ("To verify on hardware" in
  `hal/designware/README.md`), on RP1's DW_apb_i2c v2.02 and DW_apb_ssi v4.02a; that
  IC_COMP_PARAM_1 reads 3.5.1's 32-entry FIFOs; that OEOVER and OUTOVER take an I²C pin
  from the block whatever its function (Table 8), so the bus clear needs no FUNCSEL change;
  the I²C and SPI source numbers (`blocks.hpp`, from the Linux bindings).
- PWM: that a period is RANGE + 1 counts (3.4.4.1 read so; Linux pwm-rp1 writes the
  period without the - 1); that a stopped channel's output sits at CTRL.INVERT's level;
  that SET_UPDATE reads 1 until it has latched in the PWM clock domain; that RANGE and
  DUTY written to a running channel take effect at the next overflow, which sets
  CHANn_RELOAD whether or not INTE has it; that INTS is (INTR | INTF) & INTE; that PWM0
  and PWM1 are sources 5 and 41 and clocked by clk_pwm at 50 MHz by default.
- GPCLK: GPCLK_OE_CTRL at CLOCKS_MAIN + 0 with bit n for GPCLKn, and its set and clear
  aliases (Linux clk-rp1's behaviour); that GP0 to GP5 are the GPCLK generators.
- ADC (none of it is in the RP1 datasheet): the RP2040's register layout and fields
  (`adc.hpp`, 4.9.6); 96 cycles a conversion, a 4-entry FIFO, five inputs with the sensor
  as input 4 powered by TS_EN; clk_adc's default rate; the reference voltage (3.3 V taken);
  the sensor's 0.706 V at 27 degrees and -1.721 mV a degree (RP2040 4.9.5's typical
  values); that clearing START_MANY lets only the conversion in progress land; that
  INTR.FIFO is LEVEL >= THRESH and source 52 its interrupt.
- I²S: the readings designware lists for DW_apb_i2s; that I2S0 is a master build and I2S1
  and I2S2 slave builds with 16-entry FIFOs of 32-bit words, as COMP_PARAM_1 would say
  (3.7); that clk_i2s is the block's i2s_sclk with no divider between; that I2S0 to I2S2
  are sources 14 to 16; Table 4's a2 and a4 cells on GPIO 18 to 27.
- DMA: the readings designware lists for DW_axi_dmac; that RP1's build is 8 channels with
  more than 16 handshakes (Linux's device tree: dma-channels 8, snps,dma-targets 64); the
  DREQ numbers (`dma.hpp`'s `dreq`, from Linux's dt-bindings rp1.h); that the engine
  reaches the SRAM at 0xc0_2000_0000 and the blocks at 0xc0_4000_0000 plus their offset
  (Table 1); that SPI's DR takes the engine's 8- and 16-bit writes; that the DMA block is
  source 40 and clocked by clk_dma.

## Not supported
- RP1's RESETS block (0x4001_4000): it has no public register description, so blocks are
  reset by their own drivers and the chip by the root port's secondary bus reset.
- INTx and MSI: RP1 offers MSI-X; without it the chip runs polled (`route` is `no_msi`).
- CLOCKS_MAIN's frequency counter and resus, clocks_video, the PLLs' secondary and phase
  outputs, and the rate of a generator from its parents (the parent tables are not
  public): `read_generator` reports the selected index and the divider.
- The PCIE_CFG registers the firmware owns (link, PHY, power management, DBI).
- RP1's own DMA reaching host memory: it needs a translating, non-coherent DMA domain from
  the platform (`platform::pci_dma` offers only the identity one today), so DMA runs
  within RP1's SRAM.
- DMA for I²C, I²S, UART, PWM, the ADC and PIO: only SPI has a DMA path (the DREQ table
  lists the others).
- GPIO banks 1 and 2 ("reserved for internal use", 3.1): only bank 0 is driven.
- GPIO's filtered and debounced interrupts (F_M counts IO_BANK0 ticks, which need the
  TICKS block, 3.8), IRQOVER, the PROC0 and PROC1 interrupt registers (RP1's own cores),
  and PROC_RIO. F_M stays at its reset value.
- PWM's other modes (Table 31: phase-correct, PDM, PPM, the serialisers, leading edge), the
  duty FIFO and its DMA, BIND and COMMON_RANGE, the sigma-delta modulator and PHASE offsets.
- GPCLK as an input (Table 4 lists the function as input and output).
- The ADC's round-robin (RROBIN), SHIFT, DREQ and DMA captures, and the sensor's
  calibration (its constants are typical values).
- I²S: what designware's controller does not offer (other formats, data lines 1 to 3, DMA),
  and I2S2's pins (none in bank 0).

## Verification
- `rp1_test` (55 cases): identification and its refusals (vendor, device, revision, BAR1
  of 64 KiB, an absent BAR, a table that does not fit, a dead function); `map_bars` through
  the Pi 5's outbound window and its refusals; start, start twice, a clock table refused,
  the table clamped to the capability, stop with and without
  claims; claims once, move, release, a block past BAR1, the SRAM; the aliases; an MSI per
  rising edge, IACK re-sending while high, an event during the handler, an IACK overtaking
  the clear, acknowledging twice, a source already high at routing, edge sources, routing
  refusals, a small table, polled operation, unrouting and destruction, rerouting, a
  dropped link; `firmware_wait` done, timed out, gone, not an RP1; a whole reset; the
  block table; PLL validity, lock, integer and fractional power, a lock that never comes,
  an invalid setting, a dead PLL; generator dividers and their refusals; GPCLK's divider,
  pins, start, restart and stop with the pad output never on a changing generator, a
  parent PLL's LOCK, the refusals and a dropped link.
- `rp1_pwm_test`: decision 0088's PWM contract polled and by MSI over the PWM model as
  PWM0; the counts a period; inversion; a change at an overflow with no runt; a stop and a
  polarity change through the inactive level; starts side by side and a load beside a
  waiting channel (no stale read taken); a cancel before the poll writing nothing, and one
  after it changing nothing; clk_pwm stopped before and while running; the refusals; Table
  4's pins; INTE clear when idle, PWM1's vector and a dropped link.
- `rp1_adc_test`: decision 0099's ADC contract polled and by MSI over the ADC model; the
  sensor's temperature against a long double reference of RP2040 4.9.5 for every code at
  three references; TS_EN; a capture paced by DIV with no CS read; a late poll's lost
  samples; a conversion in flight kept out of the next read; the refusals and rates; a
  start during a capture refused, and reads after a refused restart failing at once; a
  cancel of a running capture, and a queued one's making `poll()` due; clk_adc stopped; a
  dropped link; INTE clear when idle.
- `rp1_gpio_test`: decision 0088's GPIO contract with static pins polled and run-time pins
  over MSI-X; the order a pin is set up in (its line moves once); claims and give-back;
  Table 4 cell by cell; the pads, overrides and VOLTAGE_SELECT; an edge as an MSI re-armed
  by the acknowledge; IRQRESET per pin; an edge during the handler, one between STATUS's
  read and IRQRESET delivered once, and a pulse there lost; a level wait's one interrupt,
  cancel, busy, give-back (its next owner may wait at once) and destruction; spurious and
  stray interrupts; a dropped link, which ends the waits with fault and keeps the edges
  already read, and which an idle bank and its pins tell when asked; polled operation; an
  idle poll touching nothing.
- `rp1_i2c_test` and `rp1_spi_test`: decision 0088's I²C and SPI contracts over designware's
  models attached as I2C1 and SPI0, polled and by MSI (native and GPIO selects); a poll per
  MSI and the acknowledge; clk_sys's rate; the bus clear through the pads (pulses seen on
  the GPIO model's wire); a GPIO select's pin; 3.6.1's counts and the slave refusals; a
  dropped link. Every case ends with nothing unmodelled reached.
- `rp1_i2s_test`: decision 0088's I²S contract over designware's DW_apb_i2s model as I2S0,
  polled and by MSI; clk_i2s unknown refused, also at a restart, which leaves an open port
  at work, and a new rate taken at the next open; another block refused; I2S1 in the
  target role without and with the far end's clock; Table 4's pins; a dropped link. Every
  case ends with nothing unmodelled reached.
- `rp1_dma_test` (6 cases): designware's DW_axi_dmac model as the DMA block, reaching the
  SRAM and SPI0 by system address; a copy within the SRAM polled and by MSI; SPI0 over DMA
  carrying 200 bytes on a native select in one select, polled and by MSI; the DREQ table;
  the SRAM domain's bounds; a lease outside the SRAM; another block refused; a dropped
  link.
- `rp1_fuzz`: a hostile configuration space and BARs; every wait ends within its bound.
  `rp1_gpio_fuzz`: hostile GPIO registers; a dropped link is never pins pending.
  `rp1_adc_fuzz`: hostile ADC registers; a capture appends only its own samples and every
  operation ends by its bound. A FIFO entry of all ones after an FCS that was not (a link
  lost between the two reads) is reached only here: no mutation covers that check.
- Mutations: `tests/mutations.json` (`tools/mutate.py --spec`), each killed by `rp1_test`
  `rp1_gpio_test` or the block tests.

## Benchmarks
`rp1_bench`, over the model, 2026-12-16, Intel Core i7-4810MQ (2.8 GHz, 8 hardware
threads, not pinned), linux-clang (clang 20, optimized), under the measurement lock on a
quiet machine (1-minute load 0.99 to 1.14, no other work), `tools/bench/collect.py
--runs 5 rp1_bench`, fastest median of five:

| Benchmark | ns/op |
|---|---|
| acknowledge and pending of a routed source | 204.4 |
| claim and release of a block | 8.3 |
| GPIO: toggle of a static pin | 9,821 |
| GPIO: a poll delivering one edge | 1,305 |

The DMA controller (a copy, an SPI transfer over DMA) has no benchmark case.
