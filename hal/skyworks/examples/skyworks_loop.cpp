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

  // Once per turn of the loop. A call takes as long as the bus does for its part, and at most
  // 22 ms more when the chip has just got its power.
  void poll(std::uint64_t now_ms) {
    if (now_ms < next_ms_)
      return;
    switch (step_) {
    case step::begin:
      if (go(now_ms, chip_->wait_ready()) && go(now_ms, chip_->select_io_3v3()) &&
          go(now_ms, chip_->identify()) && go(now_ms, chip_->preamble()))
        then(step::load, now_ms + 330); // the chip needs 300 ms, and the start took up to 22
      break;
    case step::load:
      if (go(now_ms, chip_->write_registers(plan_)) && go(now_ms, chip_->postamble()))
        then(step::lock, now_ms + 10);
      lock_by_ms_ = now_ms + 500;
      break;
    case step::lock:
    case step::run:
      watch(now_ms);
      break;
    }
  }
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
    const auto status = chip_->read_status();
    if (!go(now_ms, status)) {
      then(now, now_ms + 1000); // the bus failed, not the clock: it may run on, so look again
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
  constexpr std::array<si534x::reg_write, 3> plan{{{0x0112, 0x06}, {0x0113, 0x09}, {0x0114, 0x3b}}};

  // guide: world
  si534x::synth chip(bus, clock);
  clock_keeper keeper(chip, plan);
  int turns = 0;
  while (clock.now_us() < 8'000'000) { // 8 s
    keeper.poll(clock.now_us() / 1000);
    ++turns; // the program's own work, a millisecond of it
    clock.advance(1000);
    if (turns == 2000)
      part.power_on();                        // the power was gone for a moment
    part.nak = turns >= 4000 && turns < 5500; // a loose connector
  }
  std::printf("%d turns of the loop, and the clock %s\n", turns,
              keeper.running() ? "runs" : "does not run");
  // guide: end
  // What the model saw of the order and the waits that the chip needs.
  return part.body_early != 0 || part.out_of_order != 0 || part.before_io_vdd != 0 ? 1 : 0;
}
