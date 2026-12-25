// usb::root_watcher over the DWC2 model, whose controller is itself its one root port: the
// contract (vtr/usb/testing/root_watch.hpp) with one run() and with two.
#include <array>
#include <memory>
#include <string>
#include <vtr/allocators/testing/refused_frames.hpp>
#include <vtr/dwc2/dwc2.hpp>
#include <vtr/dwc2/testing/sim_dwc2.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/usb/root_watch.hpp>
#include <vtr/usb/testing/root_watch.hpp>

using namespace vtr;
using dwc2::testing::host_dma;
using dwc2::testing::sim_dwc2;

namespace {

using driver = dwc2::host<sim_dwc2::space::bus_type, host_dma>;

struct bed {
  static constexpr std::array<unsigned, 1> numbers{1};
  static constexpr time::duration turn = time::microseconds(125); // a microframe
  host_dma dma;
  sim_dwc2 dev{dma};
  sim::world world;
  sim::virtual_clock clock{world};
  exec::executor ex{time::clock_ref(clock)};
  driver drv;
  fixed_buffer_pool<2048, 4> pool;

  bed() { REQUIRE(drv.init(dev.bus(), dma).has_value()); }
  ~bed() {
    drv.shutdown();
    CHECK(dev.violations.empty());
    CHECK_EQ(dev.s.faults(), 0u);
    CHECK_EQ(dma.live, 0);
  }
  driver& controller() { return drv; }
  void plug(int, usb::testing::function& f) { dev.attach(&f); }
  void unplug(int) { dev.detach(); }
  bool enabled(int) { return drv.port().enabled; }
  bool poll() {
    dev.step();
    return drv.poll();
  }
  void halt() { drv.shutdown(); }
  lease buffer() { return pool.try_acquire(); }
};
static_assert(sizeof(usb::testing::detail::watch_case<bed>::watcher_type) <= 128);

std::string holds(int runs) {
  return usb::testing::root_watch_contract<refused_frames::emptied_pool>(
      [] { return std::make_unique<bed>(); }, runs);
}

} // namespace

TEST_CASE("dwc2 root watch: the contract, with one run") { CHECK_EQ(holds(1), std::string()); }

TEST_CASE("dwc2 root watch: the contract, with two runs") { CHECK_EQ(holds(2), std::string()); }
