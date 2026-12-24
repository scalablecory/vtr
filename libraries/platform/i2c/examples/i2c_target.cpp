// Target program of decision 0243: three rooms on one simulated bus, a sensor that is missing,
// a line that is held low, and two tasks that share the bus. In no CMakeLists.txt: it does not
// compile until the calls exist.
#include "i2c_target.hpp"

#include <vtr/coro/when_all.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/i2c/sim.hpp>
#include <vtr/pools/buffer_pool.hpp>

using namespace target;

// The bench: what the simulated sensor does with each byte.
struct tmp117 final : i2c::sim::target {
  explicit tmp117(double celsius) : steps(static_cast<int>(celsius * 128)) {}
  int steps;
  int sent = 0;
  bool start(bool) noexcept override { return true; } // this address is mine
  bool write(std::uint8_t reg) noexcept override {
    sent = 0;
    return reg == 0; // the one register that this model has
  }
  std::uint8_t read(bool) noexcept override {
    return static_cast<std::uint8_t>(sent++ == 0 ? steps >> 8 : steps);
  }
};

vtr::task<void> show_both(i2c::chip auto& kitchen, i2c::chip auto& freezer) {
  co_await vtr::when_all(show_room("kitchen", kitchen), show_room("freezer", freezer));
}

int main() {
  // What travels on the wire is in here. Before the bus, because the bus writes to it.
  vtr::fixed_buffer_pool<16, 3> buffers;
  i2c::sim::controller<3> bus; // room for three chips
  tmp117 warm(21.5), cold(-18.25);
  bus.connect(i2c::address::seven(0x48), warm);
  bus.connect(i2c::address::seven(0x4a), cold);

  auto kitchen = i2c::chip_at(bus, buffers, 0x48, 400'000);
  auto cellar = i2c::chip_at(bus, buffers, 0x49, 400'000); // nobody is there
  auto freezer = i2c::chip_at(bus, buffers, 0x4a, 400'000);
  if (!kitchen || !cellar || !freezer)
    return 1;

  // One after another. `run` returns when the task has ended, and moves the simulated time.
  vtr::exec::run(show_room("kitchen", *kitchen), bus);
  vtr::exec::run(show_room("cellar", *cellar), bus);

  // Both at once: the bus takes them in turn, and no transaction comes between the two halves
  // of another.
  vtr::exec::run(show_both(*kitchen, *freezer), bus);

  bus.stick_bus(100); // something holds the data line low, and does not let go
  vtr::exec::run(show_room("kitchen", *kitchen), bus);
}
// Prints:
//   kitchen: 21.50 C
//   cellar: nobody answers at this address: check the wiring and the address pins
//   kitchen: 21.50 C
//   freezer: -18.25 C
//   kitchen: a line of the bus stays low: look for a short, a missing pull-up or a stuck device
