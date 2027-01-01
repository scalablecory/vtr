// Whether virtio::disk and virtio::card give back to the page heap what they take, after starts
// that end well and starts that fail. Under a sanitizer, whose pages the heap does not count, it
// is the sanitizer that finds a leak.
#include <cstddef>
#include <string>
#include <vtr/allocators/pages.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/testing/thrown.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/virtio/card.hpp>
#include <vtr/virtio/disk.hpp>
#include <vtr/virtio/testing/sim_pc.hpp>

using namespace vtr;
using io::testing::thrown;

namespace {

struct ended {
  thrown kind = thrown::none;
  std::string words{};
};

template <class Device>
ended start(Device& device, pci::address place) {
  ended how;
  try {
    device.start(place);
  } catch (const failure& e) {
    how = {io::testing::kind_of(e), e.what()};
  }
  return how;
}

// `good` and `bad` are the places of two devices: the second one's start fails after its rings
// were taken.
template <class Device>
void check(Device& device, pci::address good, pci::address bad) {
  CHECK_EQ(start(device, good).words, "");
  device.shutdown();
  const std::size_t held = alloc::system_pages_gauge().held;
  for (int round = 0; round < 20; ++round) {
    CHECK_EQ(start(device, good).words, "");
    CHECK_EQ(start(device, good).words, ""); // over the first
    CHECK(start(device, bad).kind == thrown::invalid_argument);
    CHECK_EQ(alloc::system_pages_gauge().held, held); // before shutdown(), which gives all back
    device.shutdown();
  }
}

} // namespace

TEST_CASE("virtio disk: it gives back what it takes, also when a start fails") {
  sim::world world;
  sim::virtual_clock clock{world};
  exec::executor time{time::clock_ref(clock)};
  virtio::testing::sim_pc pc(world);
  (void)pc.add_disk();
  (void)pc.add_disk({.device = {.queue_max = 0}});
  virtio::disk disk(pc, time);
  check(disk, pc.place(0), pc.place(1));
  CHECK(!pc.has_bus(0));
  CHECK(!pc.has_bus(1));
}

TEST_CASE("virtio card: it gives back what it takes, also when a start fails") {
  sim::world world;
  sim::virtual_clock clock{world};
  exec::executor time{time::clock_ref(clock)};
  virtio::testing::sim_pc pc(world);
  (void)pc.add_card();
  (void)pc.add_card({.device = {.reject_features = true}});
  static fixed_buffer_pool<2048, 300> buffers;
  static virtio::card card(pc, time, buffers);
  check(card, pc.place(0), pc.place(1));
  CHECK_EQ(buffers.available(), 300u);
  CHECK(!pc.has_bus(0));
  CHECK(!pc.has_bus(1));
}
