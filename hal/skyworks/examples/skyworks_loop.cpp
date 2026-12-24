// Starts an Si5340 from a program's own loop, which goes on meanwhile, and starts it again
// when it lost its power or its lock.
#include <array>
#include <cstdint>
#include <cstdio>
#include <span>
#include <vtr/serial_bus/sim.hpp>
#include <vtr/skyworks/si534x.hpp>
#include <vtr/skyworks/testing/si5340_model.hpp>

namespace si534x = vtr::skyworks::si534x;

// guide: keeper
template <class Chip>
class clock_keeper {
public:
  // Both must outlive the keeper.
  clock_keeper(Chip& chip, std::span<const si534x::reg_write> plan) : chip_(&chip), plan_(plan) {}

  // Once per turn of the loop. True when the chip has just been started: its trim is gone. A
  // call takes as long as the bus does for its part, and at most 22 ms more when the chip has
  // just got its power.
  bool poll(std::uint64_t now_ms) {
    if (now_ms < next_ms_)
      return false;
    const bool ran = running();
    switch (step_) {
    case step::begin: // at 1.8 V, without select_io_3v3
      if (go(now_ms, chip_->wait_ready()) && go(now_ms, chip_->select_io_3v3()) &&
          go(now_ms, chip_->identify()) && go(now_ms, chip_->preamble()))
        then(step::load, now_ms + 400); // the chip needs 300 ms from the end of the preamble
      break;
    case step::load:
      lock_by_ms_ = now_ms + 500;
      if (go(now_ms, chip_->write_registers(plan_)) && go(now_ms, chip_->postamble()))
        then(step::lock, now_ms + 10);
      break;
    case step::lock:
    case step::run:
      watch(now_ms);
      break;
    }
    return running() && !ran;
  }
  // Whether it ran when it last answered.
  [[nodiscard]] bool running() const { return step_ == step::run; }

private:
  enum class step : std::uint8_t { begin, load, lock, run };

  void then(step next, std::uint64_t at_ms) {
    step_ = next;
    next_ms_ = at_ms;
  }
  // Whether a step was done; if not, all of them again in a second.
  bool go(std::uint64_t now_ms, const auto& done) {
    if (!done) {
      std::printf("%5llu ms: %s\n", static_cast<unsigned long long>(now_ms),
                  describe(done.error()));
      then(step::begin, now_ms + 1000);
    }
    return done.has_value();
  }
  void watch(std::uint64_t now_ms) {
    const step now = step_;
    // A chip that has just got its power back must not be asked anything else before this.
    const auto status = chip_->wait_ready().and_then([&] { return chip_->read_status(); });
    if (!go(now_ms, status)) {
      then(now, now_ms + 1000); // the bus failed, and the clock may run on, so look again
      return;
    }
    if (now == step::lock && !status->locked() && now_ms < lock_by_ms_) {
      then(step::lock, now_ms + 10);
      return;
    }
    // The sticky flags stay up when it was unlocked between two looks, or without power.
    constexpr auto unlocked = si534x::status_bit::sysincal | si534x::status_bit::lol;
    if (!status->locked() || (now == step::run && (status->sticky & unlocked) != 0)) {
      std::printf("%5llu ms: not locked, so from the beginning\n",
                  static_cast<unsigned long long>(now_ms));
      then(step::begin, now_ms + 1);
      return;
    }
    if (now == step::lock) {
      if (!go(now_ms, chip_->clear_sticky()) || !go(now_ms, chip_->enable_outputs(true)))
        return;
      std::printf("%5llu ms: the clock runs\n", static_cast<unsigned long long>(now_ms));
    }
    then(step::run, now_ms + 100); // and look again
  }

  Chip* chip_;
  std::span<const si534x::reg_write> plan_;
  step step_ = step::begin;
  std::uint64_t next_ms_ = 0;
  std::uint64_t lock_by_ms_ = 0; // when it is too late to lock
};
// guide: end

int main() {
  vtr::serial_bus::sim::clock clock;
  vtr::serial_bus::sim::i2c_controller<1> controller;
  vtr::skyworks::testing::si5340_model part(clock);
  controller.attach(0x74, part);
  vtr::serial_bus::i2c_device bus(controller, 0x74);

  // guide: world
  constexpr std::array<si534x::reg_write, 3> plan{{{0x0112, 0x06}, {0x0113, 0x09}, {0x0114, 0x3b}}};
  static_assert(si534x::list_writable(plan, {})); // a plan that is refused does not compile
  si534x::synth chip(bus, clock);
  clock_keeper keeper(chip, plan);
  int turns = 0;
  while (clock.now_us() < 8'000'000) { // 8 s
    if (keeper.poll(clock.now_us() / 1000)) {
      const auto trimmed =
          si534x::dco<decltype(chip)>::open(chip, 0, 20e-6).and_then([](auto output) {
            return output.set_offset(5e-6);
          });
      std::printf("          %s\n", trimmed ? "trimmed" : describe(trimmed.error()));
    }
    ++turns; // the program's own work, a millisecond of it
    clock.advance(1000);
    if (turns == 2000)
      part.power_on();                        // the power was gone for a moment
    part.nak = turns >= 4000 && turns < 5500; // a loose connector
  }
  std::printf("%d turns of the loop, and %.0f Hz\n", turns, part.frequency());
  // guide: end
  // What the model saw of the order and the waits that the chip needs.
  const auto wrong = part.early + part.before_io_vdd + part.body_early + part.out_of_order;
  return wrong == 0 && part.outputs_enabled() && keeper.running() ? 0 : 1;
}
