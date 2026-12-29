// What hangs on the SPI buses of a simulated Pico 2 (decision 0276). For sim_pico.hpp, which has
// two of them. Not for images.
//
// A byte takes the time that it takes on the wire, from the dividers that the program set. And the
// pins are looked at: a pin that is not handed to its block connects nothing, and a chip hears
// what comes while its select is low. That is so while a program drives it low, and while nobody
// drives it and its pad pulls it down, as each does after a reset (the RP2350's datasheet, Table
// 885), unless `spi_wires::resistor` holds it up.
#pragma once

#include <cstdint>
#include <list>
#include <vtr/pico2/testing/sim_wires.hpp>
#include <vtr/rp2350/gpio.hpp>
#include <vtr/rp2350/rp2350.hpp>
#include <vtr/rp2350/spi.hpp>
#include <vtr/rp2350/testing/models.hpp>
#include <vtr/rp2350/testing/spi_model.hpp>
#include <vtr/serial_bus/serial_bus.hpp>
#include <vtr/serial_bus/sim.hpp>

namespace vtr::pico2::testing {

// The pins that a chip is soldered to.
struct spi_wires {
  unsigned sck, mosi, miso, select;
  bool resistor = false; // from the select to 3.3 V
};

// One SPI block with its bus.
class sim_spi {
public:
  explicit sim_spi(const rp2350::testing::gpio_model& pins) : pins_(&pins) {
    model.step_on_status = false;
  }
  sim_spi(const sim_spi&) = delete;
  sim_spi& operator=(const sim_spi&) = delete;

  rp2350::testing::spi_model model;
  unsigned clashes = 0; // a byte went out while two chips were selected
  unsigned unready = 0; // a program selected a chip before its clock line had its level at rest

  // `part` hangs on these pins.
  void connect(const spi_wires& at, serial_bus::sim::spi_target& part) {
    model.devices.emplace_back().part = &chips_.emplace_back(*pins_, at, part);
    look();
  }
  // Before each access to the block: a byte is over when its time has passed.
  void before(std::int64_t now_ns, std::uint64_t clock_hz) noexcept {
    model.clk_hz = static_cast<std::uint32_t>(clock_hz);
    const std::uint32_t hz = model.rate_hz();
    const std::int64_t byte = hz == 0 ? 0 : 8'000'000'000 / hz;
    if (byte != 0 && model.enabled() && model.busy() && due_ns_ == 0)
      due_ns_ = seen_ns_ + byte; // it began when it was written, at the access before this one
    while (due_ns_ != 0 && due_ns_ <= now_ns) {
      unsigned selected = 0;
      for (const auto& one : model.devices)
        selected += one.selected ? 1 : 0;
      clashes += selected > 1 ? 1 : 0;
      model.tick();
      due_ns_ = model.busy() ? due_ns_ + byte : 0;
    }
    seen_ns_ = now_ns;
  }
  // After each access that may have moved a chip select.
  void look() {
    unsigned n = 0;
    for (const wired& one : chips_) {
      const bool pulled = pins_->driven(one.at.select) || !one.at.resistor;
      const bool low = pulled && !pins_->level[one.at.select];
      if (low && !model.devices[n].selected && pins_->driven(one.at.select) && !model.enabled())
        ++unready;
      if (low != model.devices[n].selected)
        model.select(n, low);
      ++n;
    }
  }
  void reset() noexcept {
    auto bus = model.resets.bus();
    bus.write<std::uint32_t>(rp2350::resets_regs::reset::offset,
                             1u << rp2350::testing::spi_model::reset_bit_n);
    bus.write<std::uint32_t>(rp2350::resets_regs::reset::offset, 0);
    due_ns_ = 0;
  }
  // A byte while no chip is selected is none: a select may lead to a chip that is not there.
  [[nodiscard]] unsigned faults() const noexcept {
    return model.s.faults() + model.config_live + model.fifo_misuse + model.cs_busy +
           model.rx_lost + clashes + unready;
  }

private:
  // A chip behind its wires.
  class wired final : public serial_bus::sim::spi_target {
  public:
    wired(const rp2350::testing::gpio_model& pins, const spi_wires& where,
          serial_bus::sim::spi_target& part) noexcept
        : at(where), pins_(&pins), part_(&part) {}
    void select(const serial_bus::spi_config& how) noexcept override { part_->select(how); }
    std::uint8_t exchange(std::uint8_t mosi) noexcept override {
      if (!connected(at.sck))
        return connected(at.miso) ? 0xff : 0;
      const std::uint8_t said = part_->exchange(connected(at.mosi) ? mosi : std::uint8_t{0});
      return connected(at.miso) ? said : std::uint8_t{0};
    }
    void deselect() noexcept override { part_->deselect(); }

    spi_wires at;

  private:
    [[nodiscard]] bool connected(unsigned pin) const noexcept {
      return pin < pin_count && detail::has_function(*pins_, pin, rp2350::function::spi);
    }
    const rp2350::testing::gpio_model* pins_;
    serial_bus::sim::spi_target* part_;
  };

  const rp2350::testing::gpio_model* pins_;
  std::list<wired> chips_; // whose addresses the model keeps
  std::int64_t due_ns_ = 0, seen_ns_ = 0;
};

} // namespace vtr::pico2::testing
