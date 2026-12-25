// usb::sockets and usb::stick over the DWC2 model, whose controller is itself its one root port:
// the contract (vtr/usb/testing/sockets.hpp).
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
#include <vtr/usb/sockets.hpp>
#include <vtr/usb/testing/sockets.hpp>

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
  fixed_buffer_pool<2048, 8> pool;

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
  bool poll() {
    dev.step();
    return drv.poll();
  }
  void halt() { drv.shutdown(); }
  lease buffer() { return pool.try_acquire(); }
};

std::string contract(usb::testing::sockets_part part) {
  return usb::testing::sockets_contract<refused_frames::emptied_pool>(
      [] { return std::make_unique<bed>(); }, part);
}

} // namespace

// A test each (SHARDS in CMakeLists.txt): the model steps through each microframe.
TEST_CASE("dwc2 sockets: devices that come and go, a stick, and a taker that throws") {
  CHECK_EQ(contract(usb::testing::sockets_part::devices), std::string());
}
TEST_CASE("dwc2 sockets: a hub that breaks at one of its requests") {
  CHECK_EQ(contract(usb::testing::sockets_part::broken_hub), std::string());
}
TEST_CASE("dwc2 sockets: a stop and a halt at any moment") {
  CHECK_EQ(contract(usb::testing::sockets_part::stop), std::string());
}
TEST_CASE("dwc2 sockets: no memory for a task at any turn") {
  CHECK_EQ(contract(usb::testing::sockets_part::no_frames), std::string());
}
