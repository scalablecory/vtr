// virtio::disk and virtio::card where the page heap has no page left, and whether they give back
// what they take. The test closes the heap's system, so this is a program of its own.
#include <vtr/allocators/testing/refusing_pages.hpp>

#include <cstddef>
#include <string>
#include <utility>
#include <vector>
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
  errc code{};
  thrown kind = thrown::none;
  std::string words{};
};

template <class Device>
ended start(Device& device, pci::address place) {
  ended how;
  try {
    device.start(place);
  } catch (const failure& e) {
    how = {e.code(), io::testing::kind_of(e), e.what()};
  }
  return how;
}

// `good` and `bad` are the places of two devices: the second one's start fails after its rings
// were taken.
template <class Device, class Error>
void check(Device& device, pci::address good, pci::address bad, Error no_memory) {
  constexpr std::size_t page = 4096;
  CHECK_EQ(start(device, good).words, "");
  device.shutdown();

  // From here the heap has the chunks that it has. More rounds than there are pages in them.
  alloc::testing::no_more_pages = true;
  bool all_started = true, all_refused = true;
  for (int round = 0; round < 2000; ++round) {
    all_started = start(device, good).words.empty() && all_started;
    all_started = start(device, good).words.empty() && all_started; // over the first
    all_refused = start(device, bad).kind == thrown::invalid_argument && all_refused;
  }
  CHECK(all_started);
  CHECK(all_refused);

  std::vector<std::pair<void*, std::size_t>> taken;
  for (std::size_t size = 16 * page; size >= page; size /= 2) // each size has a list of its own
    while (void* one = alloc::pages::allocate(size, page))
      taken.emplace_back(one, size);
  CHECK(taken.size() < 2000);
  const ended none = start(device, good);
  CHECK(none.code == errc::no_space);
  CHECK(none.kind == thrown::out_of_space);
  CHECK_EQ(none.words, describe(no_memory));

  for (const auto& [one, size] : taken)
    alloc::pages::deallocate(one, size, page);
  alloc::testing::no_more_pages = false;
  CHECK_EQ(start(device, good).words, "");
  device.shutdown();
}

} // namespace

TEST_CASE("virtio disk: without memory it does not start, and it gives back what it takes") {
  sim::world world;
  sim::virtual_clock clock{world};
  exec::executor time{time::clock_ref(clock)};
  virtio::testing::sim_pc pc(world);
  (void)pc.add_disk();
  (void)pc.add_disk({.device = {.queue_max = 0}});
  virtio::disk disk(pc, time);
  check(disk, pc.place(0), pc.place(1), virtio::disk_error::no_memory);
  CHECK(!pc.has_bus(0));
  CHECK(!pc.has_bus(1));
}

TEST_CASE("virtio card: without memory it does not start, and it gives back what it takes") {
  sim::world world;
  sim::virtual_clock clock{world};
  exec::executor time{time::clock_ref(clock)};
  virtio::testing::sim_pc pc(world);
  (void)pc.add_card();
  (void)pc.add_card({.device = {.reject_features = true}});
  static fixed_buffer_pool<2048, 300> buffers;
  static virtio::card card(pc, time, buffers);
  check(card, pc.place(0), pc.place(1), virtio::card_error::no_memory);
  CHECK_EQ(buffers.available(), 300u);
  CHECK(!pc.has_bus(0));
  CHECK(!pc.has_bus(1));
}
