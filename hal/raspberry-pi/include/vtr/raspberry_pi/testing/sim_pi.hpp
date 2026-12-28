// A simulated Raspberry Pi 3 with its firmware, its card slot and its USB port, for this
// component's tests and a program's own. Not for images. Its board stands where a real one does,
// and it is one of exec::run's sources:
//
//   sim::world world;
//   pi::testing::sim_pi chip(world);
//   chip.usb.attach(&keyboard);                   // a usb::testing function
//   decltype(chip)::board_type board(pi::pi3, time, chip.board());
//   pi::usb_port usb(board);
//   exec::basic_interrupt_source<pi::testing::interrupt_gate> interrupts(time);
//   chip.bind(pi::usb_interrupt, interrupts, 0);  // what a start-up does
//   exec::on_line usb_line(interrupts, 0, usb);
//   exec::run(time, work(usb), world, chip, interrupts, usb_line);
//
// Or the whole of it as a pi::computer, whose loop and interrupts are its own:
//
//   decltype(chip)::computer_type computer(chip);
//   pi::usb_port usb(computer);
//   computer.run(work(usb));
//
// It is made of the models of bcm2835 (the mailbox with a firmware behind it, the pins), of sdhci
// with sd's card, of arm's PL011, and of dwc2, behind one set of registers, and has what one of
// them does to another:
//  - the card is reached only while its six pins belong to the controller;
//  - what serial_sends() sends to pin 10 of the header is received while that pin is the PL011's,
//    and what the program writes leaves pin 8 at the baud rate, into serial_heard;
//  - the USB controller's registers read 0, and take nothing, until the firmware has switched it
//    on;
//  - the card's clock is the firmware's, and the controller says nothing of it;
//  - the watchdog counts the world's time, and a Pi that it starts again is counted and goes on.
// An interrupt is held until its device was served, as on the chip. The handler, which is a part of
// this, shuts the line when it takes it, and interrupt_gate opens it again. What a device does and
// whose interrupt arrives wakes the program. What it does without one (none is bound, or the line
// is broken) is seen only when the program looks later, a step at a time.
//
// Not modelled: a second core, the caches (what the driver cleans and invalidates is counted), the
// other blocks of the chip, and what the firmware does with the card slot itself.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/arm/testing/pl011_model.hpp>
#include <vtr/bcm2835/pins.hpp>
#include <vtr/bcm2835/testing/firmware_model.hpp>
#include <vtr/bcm2835/testing/gpio_model.hpp>
#include <vtr/bcm2835/testing/models.hpp>
#include <vtr/core/address.hpp>
#include <vtr/dwc2/testing/sim_dwc2.hpp>
#include <vtr/raspberry_pi/board.hpp>
#include <vtr/raspberry_pi/computer.hpp>
#include <vtr/sd/testing/sim_card.hpp>
#include <vtr/sdhci/testing/sim_sdhci.hpp>
#include <vtr/serial/testing/sim_receiver.hpp>
#include <vtr/time/time.hpp>

namespace vtr::raspberry_pi::testing {

// The processor's memory as the questions to the firmware need it: each page with one of them has
// a place from `first` on, in the order in which they were asked for. One a program: the members
// are static, and a new sim_pi forgets the pages.
struct memory {
  static constexpr bool coherent = false;
  static constexpr std::uint64_t first = 0x10'0000, page_bytes = 4096;
  static inline std::array<std::uintptr_t, 16> pages{};
  static inline std::size_t used = 0;
  static inline unsigned cleans = 0, invalidates = 0;

  static phys_addr phys_of(const void* at) noexcept {
    const auto address = reinterpret_cast<std::uintptr_t>(at);
    const std::uintptr_t page = address & ~std::uintptr_t{page_bytes - 1};
    std::size_t place = 0;
    while (place < used && pages[place] != page)
      ++place;
    if (place == used) {
      VTR_ASSERT(used < pages.size());
      pages[used++] = page;
    }
    return phys_addr{first + place * page_bytes + (address - page)};
  }
  // A page of words from a physical address on, as a question may go on in the next page; empty for
  // an address that nobody asked for.
  static std::span<std::uint32_t> words_at(std::uint64_t physical) noexcept {
    const std::uint64_t place = (physical - first) / page_bytes;
    if (physical < first || place >= used)
      return {};
    const std::uint64_t offset = (physical - first) % page_bytes;
    return {reinterpret_cast<std::uint32_t*>(pages[place] + offset), page_bytes / 4};
  }
  static void clean(std::span<const std::byte>) noexcept { ++cleans; }
  static void invalidate(std::span<const std::byte>) noexcept { ++invalidates; }
};

// The chip's interrupt lines, as many as this has devices.
class line_board {
public:
  static constexpr unsigned most = 4;
  // One of them, and what the program has bound to it.
  struct line {
    std::function<void()> raise{}; // nothing: not bound
    unsigned number = 0;           // at the program's source
    bool open = false, broken = false;
    std::uint64_t taken = 0;
  };
  std::array<line, most> lines{};

  void open(unsigned number) noexcept {
    for (line& each : lines)
      if (each.raise && each.number == number)
        each.open = true;
  }
};

// How a program opens a line again, for exec::basic_interrupt_source: of the sim_pi that was made
// last.
struct interrupt_gate {
  static inline line_board* of = nullptr;
  static void open(unsigned line) noexcept {
    if (of != nullptr)
      of->open(line);
  }
};

// How the devices of the chip are, and the faults of their starts. Another speed of the card's
// clock is to be the firmware's too.
struct sim_options {
  sdhci::testing::sim_options slot{
      .capabilities = 0, .base_clock_hz = 200'000'000, .loses_close_writes = true};
  dwc2::testing::sim_options usb{};
};

template <class World>
class sim_pi;

// The start-up of a pi::computer on the simulated Pi: sim_pi's computer_type has it.
template <class World>
class sim_start_up {
public:
  using memory = testing::memory;

  // `chip` outlives it.
  explicit sim_start_up(sim_pi<World>& chip) noexcept
      : clock{&chip.world()}, idle{&chip}, chip_(&chip) {}

  // The world's time.
  struct world_clock {
    World* world;
    [[nodiscard]] time::instant now() const noexcept { return world->now(); }
  } clock;
  // The world, and the Pi in it, as the loop's source that sleeps.
  struct sleeper {
    sim_pi<World>* chip;
    bool poll() {
      const bool any = chip->world().poll();
      return chip->poll() || any;
    }
    void wait(time::instant until) { chip->world().wait(until); }
    void stalled(std::size_t spawned) const { chip->world().stalled(spawned); }
  } idle;

  // Nothing is at the address: chip() has the registers.
  volatile void* map_registers(std::uint64_t at, std::uint64_t) const noexcept {
    return chip_->refuses_registers
               ? nullptr
               : reinterpret_cast<volatile void*>(static_cast<std::uintptr_t>(at));
  }
  volatile void* map_screen(std::uint64_t at, std::uint64_t size) const {
    return chip_->map_screen(at, size);
  }
  template <class Source>
  bool bind(Source& source, unsigned bank, unsigned number, unsigned line) const {
    const interrupt which{static_cast<std::uint8_t>(bank), static_cast<std::uint8_t>(number)};
    if (which == chip_->unbound)
      return false;
    chip_->bind(which, source, line);
    return true;
  }
  static void open(unsigned line) noexcept { interrupt_gate::open(line); }
  [[nodiscard]] auto chip() const noexcept { return chip_->board(); }

private:
  sim_pi<World>* chip_;
};

// The Pi (above). `World` is a sim::world.
template <class World>
class sim_pi {
public:
  // The registers from one block's first one on.
  class registers {
  public:
    registers() noexcept = default;
    registers(sim_pi& of, std::uint32_t block) noexcept : pi_(&of), block_(block) {}
    template <class T>
    [[nodiscard]] T read(std::uint32_t offset) {
      return pi_->template read<T>(block_, offset);
    }
    template <class T>
    void write(std::uint32_t offset, T value) {
      pi_->write(block_, offset, value);
    }

  private:
    sim_pi* pi_ = nullptr;
    std::uint32_t block_ = 0;
  };
  // What a board is made of, in the place of a mapped_chip.
  class chip_type {
  public:
    using registers = sim_pi::registers;
    using dma_type = dwc2::testing::host_dma;
    explicit chip_type(sim_pi& of) noexcept : pi_(&of) {}
    [[nodiscard]] registers at(std::uint32_t offset) const noexcept { return {*pi_, offset}; }
    [[nodiscard]] dma_type& dma() noexcept { return pi_->mappings; }

  private:
    sim_pi* pi_;
  };
  using board_type = raspberry_pi::board<memory, chip_type>;
  // `computer_type computer(chip);` is the pi::computer of this Pi.
  using computer_type = raspberry_pi::computer<sim_start_up<World>>;

  explicit sim_pi(World& world, const sim_options& how = {})
      : slot(card, how.slot), usb(mappings, how.usb), world_(&world) {
    memory::used = 0;
    serial.step_on_fr = false; // the world's time moves it
    mailbox.find_words = [](std::uint32_t bus) {
      return memory::words_at(bus - pi3.ram_on_the_bus);
    };
    mailbox.firmware = [this](std::uint32_t* words, std::uint32_t count) {
      firmware(words, count);
    };
    interrupt_gate::of = &lines_;
  }
  sim_pi(const sim_pi&) = delete;
  sim_pi& operator=(const sim_pi&) = delete;
  ~sim_pi() {
    if (interrupt_gate::of == &lines_)
      interrupt_gate::of = nullptr;
  }

  [[nodiscard]] chip_type board() noexcept { return chip_type(*this); }
  [[nodiscard]] World& world() noexcept { return *world_; }

  // The memory of the picture, which the firmware has given out and the program drew on.
  [[nodiscard]] std::span<const std::byte> picture() const noexcept { return picture_; }
  volatile void* map_screen(std::uint64_t at, std::uint64_t size) {
    picture_at = at;
    picture_.assign(refuses_screen ? 0 : size, std::byte{0});
    return refuses_screen ? nullptr : picture_.data();
  }
  std::uint64_t picture_at = 0; // its physical address

  // Wires `which` to `line` of the program's interrupt source, which outlives this, or is not
  // polled after it.
  template <class Source>
  void bind(interrupt which, Source& source, unsigned line) {
    auto& bound = lines_.lines[index(which)];
    bound.raise = [&source, line] { source.raise(line); };
    bound.number = line;
  }

  // What a device at the header's serial port sends from now on, or behind what it sends already,
  // at the port's baud rate: `flags` are the PL011's of a damaged character (arm::pl011::dr_fe),
  // for all of it. This outlives it.
  void serial_sends(std::string_view text, std::uint16_t flags = 0) {
    const time::duration each = serial::testing::character_time(serial_baud());
    if (serial_free_ < world_->now())
      serial_free_ = world_->now();
    for (const char c : text) {
      const auto what = static_cast<std::uint16_t>(static_cast<std::uint8_t>(c) | flags);
      serial_free_ += each;
      world_->after(serial_free_ - world_->now(), [this, what] {
        if (serial_is_wired())
          serial.receive(what);
      });
    }
  }
  // What the device at the header has heard from pin 8, and what it does with each line of it:
  //   chip.on_serial_line = [&](std::string_view line) { if (line == "S") chip.serial_sends(...);
  //   };
  std::string serial_heard{};
  std::function<void(std::string_view)> on_serial_line{};
  bool serial_stands_still = false; // the UART's clock is off, and nothing leaves it
  // The baud rate that the program has set, from the firmware's clock and the PL011's divisor in
  // 64ths (DDI 0183 3.3.6); 115,200 before it has.
  [[nodiscard]] std::uint32_t serial_baud() const {
    const std::uint64_t divisor = serial.reg(arm::pl011::ibrd::offset) * std::uint64_t{64} +
                                  serial.reg(arm::pl011::fbrd::offset);
    const std::uint64_t clock_hz = firmware.clocks[bcm2835::clock_id::uart].rate;
    return divisor == 0 ? 115'200 : static_cast<std::uint32_t>(clock_hz * 4 / divisor);
  }

  // --- faults: those of the models too ---
  bool card_in = true;       // a card is in the slot
  std::uint32_t strange = 0; // accesses to blocks that this does not have
  // What the start-up of a computer cannot do.
  bool refuses_registers = false, refuses_screen = false;
  interrupt unbound{0xff, 0};
  // A line that never fires.
  void break_line(interrupt which, bool broken = true) {
    lines_.lines[index(which)].broken = broken;
  }

  // --- what it saw ---
  // How often the processor took the interrupt.
  [[nodiscard]] std::uint64_t interrupts(interrupt which) const {
    return lines_.lines[index(which)].taken;
  }
  // The six pins of the slot belong to its controller.
  [[nodiscard]] bool card_is_wired() const {
    for (const auto& pin : bcm2835::pin_groups::card_sdhci)
      if (pins.function(pin.pin) != pin.function)
        return false;
    return true;
  }
  // The PL011 is at the header, and nowhere else.
  [[nodiscard]] bool serial_is_wired() const {
    using f = bcm2835::gpio_function;
    return pins.function(14) == f::alt0 && pins.function(15) == f::alt0 &&
           pins.function(33) != f::alt3;
  }
  [[nodiscard]] bool usb_has_power() const {
    return firmware.domains[bcm2835::power_device::usb_hcd].on;
  }

  // --- its parts ---
  bcm2835::testing::firmware_model firmware{};
  bcm2835::testing::mailbox_model mailbox{};
  bcm2835::testing::gpio_model pins{};
  arm::testing::pl011_model serial{};
  bcm2835::testing::pm_model power{}; // the watchdog: `resets` counts how often it bit
  sd::testing::sim_card card{};
  sdhci::testing::sim_sdhci<> slot;
  dwc2::testing::host_dma mappings{};
  dwc2::testing::sim_dwc2 usb;

  // --- an event source for exec::run ---
  bool poll() {
    const time::instant now = world_->now();
    const bool later = now > worked_at_;
    worked_at_ = now;
    count_down();
    card.removed = !card_in || !card_is_wired();
    bool any = false;
    if (later || tells(usb_interrupt))
      any = usb_has_power() && usb.step();
    if (later || tells(card_interrupt))
      any = slot.step() || any;
    any = deliver(mailbox_interrupt, mailbox.interrupts()) || any;
    any = deliver(serial_interrupt, serial_interrupts()) || any;
    any = deliver(usb_interrupt, usb_has_power() && usb.irq()) || any;
    return deliver(card_interrupt, slot.irq()) || any;
  }
  // Only an interrupt wakes the program.
  [[nodiscard]] time::instant next_deadline() const noexcept { return time::instant::max(); }

private:
  static constexpr unsigned index(interrupt which) noexcept {
    return which == usb_interrupt      ? 0u
           : which == card_interrupt   ? 1u
           : which == serial_interrupt ? 3u
                                       : 2u;
  }
  [[nodiscard]] bool serial_interrupts() const noexcept {
    return (serial.raw_status() & serial.reg(arm::pl011::imsc::offset)) != 0;
  }
  bool tells(interrupt which) const {
    const auto& line = lines_.lines[index(which)];
    return line.raise && !line.broken;
  }
  // The handler: it shuts the line, and wakes the program.
  bool deliver(interrupt which, bool held) {
    auto& line = lines_.lines[index(which)];
    if (!held || !line.open || !tells(which))
      return false;
    line.open = false;
    ++line.taken;
    line.raise();
    world_->after({}, [] {});
    return true;
  }

  // The watchdog's ticks since it was last looked at.
  void count_down() {
    const std::int64_t ticks = world_->now().ns * bcm2835::watchdog_ticks_per_s / 1'000'000'000;
    power.run(static_cast<std::uint32_t>(ticks - counted_));
    counted_ = ticks;
  }

  // What has left pin 8 since it was last looked at.
  void send_serial() {
    const time::instant now = world_->now();
    const time::duration each = serial::testing::character_time(serial_baud());
    while (!serial.tx.empty() && !serial_stands_still && now - serial_moved_ >= each) {
      serial.step();
      serial_moved_ += each;
      const char c = static_cast<char>(serial.wire.back());
      if (!serial_is_wired())
        continue;
      serial_heard += c;
      if (c != '\r' && c != '\n')
        serial_line_ += c;
      else if (const std::string line = std::exchange(serial_line_, {});
               !line.empty() && on_serial_line)
        on_serial_line(line);
    }
    if (serial.tx.empty() || serial_stands_still)
      serial_moved_ = now;
  }

  template <class T>
  T read(std::uint32_t from, std::uint32_t offset) {
    switch (from) {
    case block::mailbox:
      return mailbox.s.bus().template read<T>(offset);
    case block::power:
      count_down();
      return power.s.bus().template read<T>(offset);
    case block::pins:
      return pins.s.bus().template read<T>(offset);
    case block::serial:
      send_serial();
      return serial.bus().template read<T>(offset);
    case block::card:
      return slot.bus().template read<T>(offset);
    case block::usb:
      return usb_has_power() ? usb.bus().template read<T>(offset) : T{0};
    default:
      ++strange;
      return T{0};
    }
  }
  template <class T>
  void write(std::uint32_t to, std::uint32_t offset, T value) {
    switch (to) {
    case block::mailbox:
      mailbox.s.bus().template write<T>(offset, value);
      if (mailbox.interrupts() && tells(mailbox_interrupt)) // the firmware answers by itself
        world_->after({}, [] {});
      return;
    case block::power:
      count_down();
      return power.s.bus().template write<T>(offset, value);
    case block::pins:
      return pins.s.bus().template write<T>(offset, value);
    case block::serial:
      send_serial();
      return serial.bus().template write<T>(offset, value);
    case block::card:
      return slot.bus().template write<T>(offset, value);
    case block::usb:
      if (usb_has_power())
        usb.bus().template write<T>(offset, value);
      return;
    default:
      ++strange;
    }
  }

  World* world_;
  line_board lines_{};
  time::instant worked_at_{};
  time::instant serial_free_{};  // when the device at the serial port has sent all of it
  time::instant serial_moved_{}; // when a character last left pin 8, or none was there to leave
  std::string serial_line_{};    // that is leaving
  std::int64_t counted_ = 0;     // the watchdog's ticks of the world's time so far
  std::vector<std::byte> picture_{};
};

} // namespace vtr::raspberry_pi::testing
