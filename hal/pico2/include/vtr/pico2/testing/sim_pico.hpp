// A simulated Pico 2 for a program's own tests: the register models of vtr/rp2350/testing
// behind one chip, with a time that passes and a processor that sleeps (decision 0276). Not for
// images.
//
//   pico::testing::sim_pico board;
//   pico::basic_computer computer(board.chip(), pico::led);
//   board.at(time::seconds(3), [&] { ... what happens in the world ... });
//   auto [lamp] = computer.start();
//   computer.run(blink_for(computer.time(), lamp, time::seconds(5)));
//   CHECK_EQ(board.pins.transitions(25), 10u);
//
// What it does as the chip's datasheet says, and what it notices:
//   - A block is in reset until the program takes it out. A register that is read or written
//     before that is counted in `in_reset`; on the chip it is a bus fault.
//   - The timer counts what its tick generator gives, from the clock that the program set up. So
//     a wrong divider gives a wrong time.
//   - The processor sleeps until an interrupt that is enabled is pending. One that comes while
//     it is awake stays pending until it is cleared, and at once again while its cause lasts.
//     A sleep that nothing would end panics: "the program sleeps for ever".
//   - `taken`: interrupts that came while they were not masked. A vtr program has no handler for
//     one.
//
// What it does not know: how long the processor computes. Time passes with each access to a
// register (access_ns) and in the sleep, and nowhere else.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vtr/core/panic.hpp>
#include <vtr/pico2/basic_computer.hpp>
#include <vtr/pico2/last_words.hpp>
#include <vtr/pico2/testing/sim_adc.hpp>
#include <vtr/pico2/testing/sim_sound.hpp>
#include <vtr/pico2/testing/sim_spi.hpp>
#include <vtr/pico2/testing/sim_usb.hpp>
#include <vtr/pico2/testing/sim_wires.hpp>
#include <vtr/pico2/text_sink.hpp>
#include <vtr/regs/regs.hpp>
#include <vtr/rp2350/gpio.hpp>
#include <vtr/rp2350/pwm.hpp>
#include <vtr/rp2350/rp2350.hpp>
#include <vtr/rp2350/testing/clocks_model.hpp>
#include <vtr/rp2350/testing/models.hpp>
#include <vtr/rp2350/testing/pwm_model.hpp>
#include <vtr/rp2350/testing/ticks_model.hpp>
#include <vtr/rp2350/testing/watchdog_model.hpp>
#include <vtr/rp2350/timer.hpp>
#include <vtr/serial_bus/sim.hpp>
#include <vtr/time/time.hpp>

namespace vtr::pico2::testing {

// The board: its blocks, its time, and what happens to it.
class sim_pico {
public:
  // The registers of one block.
  class registers {
  public:
    registers() noexcept = default;
    registers(sim_pico* of, std::uintptr_t block) noexcept : of_(of), block_(block) {}
    template <regs::word T>
    [[nodiscard]] T read(std::uint32_t offset) noexcept {
      return static_cast<T>(of_->read(block_, offset));
    }
    template <regs::word T>
    void write(std::uint32_t offset, T value) noexcept {
      of_->write(block_, offset, static_cast<std::uint32_t>(value));
    }

  private:
    sim_pico* of_ = nullptr;
    std::uintptr_t block_ = 0;
  };
  // What a basic_computer takes as its chip. The board outlives it.
  class chip_type {
  public:
    using registers = sim_pico::registers;
    explicit chip_type(sim_pico& of) noexcept : of_(&of) {}
    [[nodiscard]] registers at(std::uintptr_t block) const noexcept { return {of_, block}; }
    void mask_interrupts() const noexcept { of_->masked = true; }
    void sleep() const noexcept { of_->sleep(); }
    [[nodiscard]] std::uint32_t dma_address(const void* memory, std::size_t size) const {
      return of_->sound.dma.address_of(memory, size);
    }
    [[nodiscard]] last_words& words() const noexcept { return of_->words; }
    void go_on_after_end(const after_end* what) const noexcept { of_->ending = what; }
    [[nodiscard]] std::uint32_t build() const noexcept { return of_->build; }

  private:
    sim_pico* of_;
  };

  sim_pico() noexcept { timer.per_read = 0; } // the board's own time moves it
  sim_pico(const sim_pico&) = delete;
  sim_pico& operator=(const sim_pico&) = delete;

  [[nodiscard]] chip_type chip() noexcept { return chip_type(*this); }

  // Time since the board got its power.
  [[nodiscard]] time::duration now() const noexcept { return time::nanoseconds(now_ns_); }
  // Does `what` at that time, or with the next access if it has passed.
  void at(time::duration when, std::function<void()> what) {
    events_.emplace(when.ns, std::move(what));
  }

  rp2350::testing::clocks_model clocks;
  rp2350::testing::gpio_model pins;
  rp2350::testing::timer_model timer;
  std::array<sim_i2c, 2> i2c;
  std::array<sim_spi, 2> spi{sim_spi(pins), sim_spi(pins)};
  std::array<sim_uart, 2> uart{sim_uart(0), sim_uart(1)};
  rp2350::testing::pwm_model pwm;
  // What lies at the analogue pins, and the chip's warmth: `adc.apply(26, 1.5)`, `adc.warm(40)`.
  sim_adc adc;
  // PIO0, the DMA, and an amplifier: `sound.connect(20, 18)`.
  sim_sound sound{pins};
  // The USB socket, for a sim_computer (sim_usb.hpp).
  sim_usb usb;
  // The memory that no start-up clears, and what the program's part goes on with after its end.
  last_words words{};
  const after_end* ending = nullptr;
  std::uint32_t build = 1; // which program is on the board
  // The program computes for so long, and touches no register.
  void compute(time::duration much) noexcept { pass(much.ns); }
  // The end of the program, as a start-up does it: `last` is said, and what goes on after the end
  // is called for so long.
  void end_program(const char* last, time::duration much) {
    if (ending != nullptr)
      ending->over();
    if (*last != '\0')
      say(last);
    serve_after_end(much);
  }
  void serve_after_end(time::duration much) {
    for (const std::int64_t end = now_ns_ + much.ns; now_ns_ < end; pass(20'000))
      if (ending != nullptr)
        ending->serve();
  }
  // When it ends the chip would start anew. The board only notes that, and counts it as a fault.
  rp2350::testing::watchdog_model dog;
  // What the end of the watchdog does to the chip, now: every block goes into its reset, and each
  // pin keeps the level of this instant, one that PWM switches too. The clocks run on.
  void restart_by_watchdog() noexcept {
    write(rp2350::base::resets, rp2350::resets_regs::reset::offset, 0x1fff'3fff); // no PLL
    pins.reset_sio();
    sound.listen();
    dog.begin_anew();
    ending = nullptr;
    enabled_ = pending_ = 0;
    masked = false;
  }

  // How much of the time a pin is high now, from 0 to 1. A pin that PWM drives is seen here, and
  // not in `pins.level`.
  [[nodiscard]] double high_share(unsigned pin) const noexcept {
    if (!detail::has_function(pins, pin, rp2350::function::pwm) ||
        (pins.pad(pin) & (rp2350::gpio_regs::pad_iso | rp2350::gpio_regs::pad_od)) != 0)
      return pins.level[pin] ? 1 : 0;
    const unsigned slice = rp2350::pwm_slice_of(pin);
    return static_cast<double>(pwm.high(slice, rp2350::pwm_output_of(pin))) /
           static_cast<double>(pwm.period(slice));
  }

  // The board's time for the models of the chips on its wires, in microseconds.
  serial_bus::sim::clock chips_time;
  // Connects a chip's model to two pins, which outlives the board. It answers at `address` while
  // the pins are an I2C bus. The bus takes the time that it has on a board; pull-ups are not
  // looked at.
  void connect(unsigned sda, unsigned scl, std::uint8_t address,
               serial_bus::sim::i2c_target& part) {
    i2c[sda / 2 % 2].connect(sda, scl, address, part);
  }
  // The same for a chip on SPI: `connect({.sck = 18, .mosi = 19, .miso = 16, .select = 17}, part)`.
  // It is told its clock's rate and mode when it is selected.
  void connect(const spi_wires& at, serial_bus::sim::spi_target& part) {
    spi[at.sck / 8 % 2].connect(at, part);
  }
  // What somebody hears who listens to a pin at 115,200 baud.
  [[nodiscard]] const std::string& heard(unsigned pin) const noexcept {
    return uart[(pin + 4) / 8 % 2].heard[pin];
  }

  // --- faults to plant ---------------------------------------------------------------------
  // The crystal is `clocks.xin_hz = 0`, a clock that does not settle `clocks.pll_never_locks`.
  std::uint32_t stuck_in_reset = 0;   // blocks that, once in, never come out, as bits of RESETS
  rp2350::testing::ticks_model ticks; // `ticks.timer0.dead`: the timer's does not start

  // --- what was seen -----------------------------------------------------------------------
  unsigned in_reset = 0;     // accesses to a block that was in its reset
  unsigned unknown = 0;      // accesses to an address where the chip has no block of these
  unsigned taken = 0;        // interrupts that came unmasked
  unsigned sleeps = 0;       // how often the processor slept
  std::int64_t slept_ns = 0; // and how long together
  bool masked = false;       // whether interrupts are masked
  std::int64_t access_ns = 20;

  // Everything that a correct program never causes. 0, or how many.
  [[nodiscard]] unsigned faults() const noexcept {
    return in_reset + unknown + ticks.unknown + taken + clocks.faults() + pins.faults() +
           timer.s.faults() + i2c[0].faults() + i2c[1].faults() + spi[0].faults() +
           spi[1].faults() + uart[0].faults() + uart[1].faults() + pwm.registers.faults() +
           pwm.cut + pwm.unmodelled + sound.faults() + dog.registers.faults() + dog.psm.faults() +
           (dog.ended ? 1 : 0) + usb.faults() + adc.faults();
  }
  // The interrupt lines that the program has enabled.
  [[nodiscard]] std::uint64_t enabled() const noexcept { return enabled_; }

private:
  static constexpr unsigned no_reset = 32; // a block that is always there
  __extension__ using wide = unsigned __int128;

  // The block at `base`, given to `act` as its bus, and its bit in RESETS
  // (detail/sim_pico_blocks.hpp).
  template <class F>
  void with(std::uintptr_t base, F&& act) noexcept;
  [[nodiscard]] std::uint32_t stuck() const noexcept { return stuck_in_reset & went_in_; }
  std::uint32_t went_in_ = ~std::uint32_t{0}; // the blocks that are in their reset, or stuck there
  [[nodiscard]] bool held(unsigned bit) const noexcept {
    return bit < 32 && (((clocks.resets.peek(0) | stuck()) >> bit) & 1u) != 0;
  }

  std::uint32_t read(std::uintptr_t block, std::uint32_t offset) noexcept {
    pass(access_ns);
    if (block == rp2350::base::ticks)
      return ticks.read(offset);
    if (block == nvic::base)
      return 0; // the driver reads none
    std::uint32_t value = 0;
    with(block, [&](auto bus, unsigned bit) {
      // The clocks' driver writes a PLL's power register while the PLL is in reset, which the
      // chip allows; the others are not there.
      if (held(bit) && !is_pll(bit)) {
        ++in_reset;
        return;
      }
      value = bus.template read<std::uint32_t>(offset);
      if (block == rp2350::base::resets && offset == rp2350::resets_regs::reset_done::offset)
        value &= ~stuck();
    });
    return value;
  }
  void write(std::uintptr_t block, std::uint32_t offset, std::uint32_t value) noexcept {
    pass(access_ns);
    if (block == rp2350::base::ticks)
      return ticks.write(offset, value);
    if (block == nvic::base)
      return write_nvic(offset, value);
    const bool may_close = block == rp2350::base::resets || block == rp2350::base::pads_bank0;
    if (may_close) { // a pad that closes keeps what PWM or the PIO gives it now
      detail::give_levels(pwm, pins);
      sound.give_levels(pins);
    }
    if (block == rp2350::base::adc)
      adc.before(offset, value, pins);
    with(block, [&](auto bus, unsigned bit) {
      if (held(bit) && !is_pll(bit))
        ++in_reset;
      else
        bus.template write<std::uint32_t>(offset, value);
    });
    if (block == rp2350::base::resets)
      forget();
    for (sim_spi& one : spi)
      one.look();
    if (may_close)
      pins.peripheral_out.fill(-1);
    sound.listen();
    look();
  }
  // What is in its reset has lost its state. Only the PLLs keep theirs, which the chip's do not.
  void forget() noexcept {
    went_in_ = stuck() | static_cast<std::uint32_t>(clocks.resets.peek(0));
    using rp2350::block_reset;
    const auto lost = [&](block_reset block, unsigned n = 0) {
      return held(static_cast<unsigned>(block) + n);
    };
    if (lost(block_reset::timer0)) {
      timer.reset();
      part_ = 0;
    }
    for (unsigned n = 0; n < 2; ++n) {
      if (lost(block_reset::i2c0, n))
        i2c[n].reset();
      if (lost(block_reset::spi0, n))
        spi[n].reset();
      if (lost(block_reset::uart0, n))
        uart[n].reset();
    }
    pins.reset(lost(block_reset::io_bank0), lost(block_reset::pads_bank0));
    if (lost(block_reset::pwm))
      pwm.reset();
    if (lost(block_reset::adc))
      adc.model.reset();
    if (lost(block_reset::dma))
      sound.dma.reset();
    if (lost(block_reset::pio0))
      sound.pio.reset();
    usb.model.hold_in_reset(lost(block_reset::usbctrl));
  }
  static constexpr bool is_pll(unsigned bit) noexcept {
    return bit == static_cast<unsigned>(rp2350::block_reset::pll_sys) ||
           bit == static_cast<unsigned>(rp2350::block_reset::pll_usb);
  }

  void write_nvic(std::uint32_t offset, std::uint32_t value) noexcept {
    const std::uint64_t bits = std::uint64_t{value} << ((offset & 4) * 8);
    switch (offset & ~std::uint32_t{4}) {
    case nvic::enable:
      enabled_ |= bits;
      break;
    case nvic::disable:
      enabled_ &= ~bits;
      break;
    case nvic::clear_pending:
      pending_ &= ~bits;
      break;
    default:
      ++unknown;
    }
    look();
  }

  // The interrupt lines that are up now (datasheet 3.2).
  [[nodiscard]] std::uint64_t lines() noexcept {
    std::uint64_t up = (timer.s.peek(rp2350::timer_regs::intr::offset) |
                        timer.s.peek(rp2350::timer_regs::intf::offset)) &
                       timer.s.peek(rp2350::timer_regs::inte::offset);
    for (std::uint32_t bank = 0; bank < 6; ++bank)
      if (pins.io.bus().read<std::uint32_t>(rp2350::gpio_regs::proc0_ints0 + 4 * bank) != 0)
        up |= std::uint64_t{1} << io_bank0_line;
    if (pwm.interrupt())
      up |= std::uint64_t{1} << rp2350::pwm_interrupt_line;
    if (adc.model.interrupt())
      up |= std::uint64_t{1} << rp2350::adc_interrupt_line;
    if (usb.model.interrupts())
      up |= std::uint64_t{1} << usb_line;
    return up | sound.lines();
  }
  void look() noexcept {
    pending_ |= lines();
    if (!masked && (pending_ & enabled_) != 0)
      ++taken;
  }

  // The timer's counts in one second.
  [[nodiscard]] std::uint64_t counts_hz() const noexcept {
    if (held(static_cast<unsigned>(rp2350::block_reset::timer0)) || !runs(1u << 19))
      return 0;
    if ((timer.s.peek(rp2350::timer_regs::source::offset) & 1u) != 0)
      return clocks.sys_hz();
    return runs(3u << 17) ? ticks.timer0.hz(clocks.ref_hz()) : 0;
  }
  // Whether the gates let these clocks run now, as bits of WAKE_EN1 and SLEEP_EN1 (datasheet
  // 6.5.2): 19 is the timer's, 18 and 17 are the tick generators'. The others are not looked at.
  [[nodiscard]] bool runs(std::uint32_t those) const noexcept {
    namespace c = rp2350::clocks_regs;
    return (~clocks.clocks.peek(asleep_ ? c::sleep_en1 : c::wake_en1) & those) == 0;
  }
  bool asleep_ = false; // the other core always is
  // Time passes, with what happens in it. An event may be due in the middle.
  void pass(std::int64_t ns) noexcept {
    const std::int64_t end = now_ns_ + ns;
    while (!events_.empty() && events_.begin()->first <= end) {
      auto due = events_.extract(events_.begin());
      move_to(due.key() > now_ns_ ? due.key() : now_ns_);
      due.mapped()();
      look();
    }
    move_to(end);
    look();
  }
  void move_to(std::int64_t ns) noexcept {
    const auto counted = [passed = ns - now_ns_](wide& part, std::uint64_t hz) {
      part += static_cast<wide>(passed) * hz;
      const auto whole = static_cast<std::uint64_t>(part / 1'000'000'000);
      part %= 1'000'000'000;
      return whole;
    };
    timer.advance(counted(part_, counts_hz()));
    pwm.advance(counted(pwm_part_, clocks.sys_hz()));
    adc.model.advance(counted(adc_part_, clocks.adc_hz()));
    sound.pass(counted(sound_part_, clocks.sys_hz()));
    dog.tick(counted(dog_part_, runs(3u << 17) ? ticks.watchdog.hz(clocks.ref_hz()) : 0));
    now_ns_ = ns;
    usb.pass(ns);
    chips_time.advance(static_cast<std::uint64_t>(ns / 1000) - chips_time.now_us());
    for (sim_uart& u : uart)
      u.pass(ns, clocks.peri_hz(), pins);
  }
  // How long until the next of the timer's alarms, or -1.
  [[nodiscard]] std::int64_t until_alarm() const noexcept {
    const std::uint64_t hz = counts_hz();
    std::int64_t least = -1;
    for (unsigned n = 0; hz != 0 && n < 4; ++n) {
      if (((timer.s.peek(rp2350::timer_regs::armed::offset) >> n) & 1u) == 0)
        continue;
      const auto away = static_cast<std::uint32_t>(timer.alarm[n] - timer.count);
      const std::uint64_t counts = away == 0 ? std::uint64_t{1} << 32 : away;
      const auto wait = static_cast<std::int64_t>(
          (static_cast<wide>(counts) * 1'000'000'000 - part_ + hz - 1) / hz);
      if (least < 0 || wait < least)
        least = wait;
    }
    return least;
  }
  // `least`, or less when a block raises its interrupt in so many cycles of its clock, 0 for never;
  // `part` is what it counts of the next one. Less than 0 is never too.
  static std::int64_t sooner(std::int64_t least, std::uint64_t cycles, std::uint64_t hz,
                             wide part) noexcept {
    if (cycles == 0 || hz == 0)
      return least;
    const auto wait =
        static_cast<std::int64_t>((static_cast<wide>(cycles) * 1'000'000'000 - part + hz - 1) / hz);
    return least < 0 || wait < least ? wait : least;
  }
  void sleep() noexcept {
    ++sleeps;
    const std::int64_t from = now_ns_;
    look();
    asleep_ = true;
    while ((pending_ & enabled_) == 0) {
      std::int64_t next = sooner(until_alarm(), pwm.until_interrupt(), clocks.sys_hz(), pwm_part_);
      next = sooner(next, adc.model.until_interrupt(), clocks.adc_hz(), adc_part_);
      if (!events_.empty()) {
        const std::int64_t event = events_.begin()->first - now_ns_;
        next = next < 0 || event < next ? (event < 0 ? 0 : event) : next;
      }
      if (sound.can_interrupt(enabled_) && (next < 0 || next > sound_look_ns))
        next = sound_look_ns;
      if (const std::int64_t computer = usb.until_computer();
          computer >= 0 && (next < 0 || computer < next))
        next = computer;
      if (next < 0)
        vtr::panic("sim_pico: the program sleeps for ever: no interrupt that it enabled can come");
      pass(next);
    }
    asleep_ = false;
    slept_ns += now_ns_ - from;
  }

  static constexpr unsigned io_bank0_line = 21, usb_line = 14;
  // How often a sleep looks for an interrupt of the PIO or the DMA: a sixth of a frame.
  static constexpr std::int64_t sound_look_ns = 3'400;

  std::int64_t now_ns_ = 0;
  // Parts of a count, in billionths: of the timer, of the clock of PWM and sound, of the
  // watchdog, and of the converter.
  wide part_ = 0, pwm_part_ = 0, sound_part_ = 0, dog_part_ = 0, adc_part_ = 0;
  std::multimap<std::int64_t, std::function<void()>> events_;
  std::uint64_t enabled_ = 0, pending_ = 0;
};

} // namespace vtr::pico2::testing

#include <vtr/pico2/testing/detail/sim_pico_blocks.hpp> // IWYU pragma: export
