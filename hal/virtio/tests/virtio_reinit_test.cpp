// virtio-net's init called again: on a driver that runs, with the next device, and after a
// device of several pairs has failed; the settings it takes, and the words for what it answers.
#include "net_fixture.hpp"
#include "sim_device.hpp"

#include <array>
#include <cstddef>
#include <optional>
#include <vtr/coro/task.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/testing/error_texts.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/virtio/net.hpp>

using namespace vtr;
using virtio::testing::host_dma;
using virtio::testing::sim_net_device;
using driver = virtio::testing::net_driver;
using fixture = virtio::testing::net_fixture;

TEST_CASE("virtio: each error of init has words") {
  using virtio::init_error;
  CHECK_EQ(vtr::testing::error_text_fault(init_error::no_version_1, init_error::bad_queue), "");
}

TEST_CASE("virtio: valid() says which queue sizes init takes as they are written") {
  using virtio::net_config;
  CHECK(net_config{}.valid());
  CHECK(net_config{.queue_size = 2}.valid());
  for (const std::uint16_t size : std::array<std::uint16_t, 5>{0, 1, 3, 192, 512})
    CHECK(!net_config{.queue_size = size}.valid());
  CHECK(fixture(sim_net_device::options(), 2).ok);
  CHECK(!fixture(sim_net_device::options(), 1).ok);
}

TEST_CASE("virtio: a device that left the bus gives its buffers back, and init refuses it") {
  for (const bool seen : {false, true}) { // by link_changed(), whose status says NEEDS_RESET
    fixture f;
    REQUIRE(f.ok);
    f.dev.gone = true;
    if (seen)
      CHECK(f.drv.link_changed() == std::optional<bool>(false));
    else
      f.drv.shutdown();
    CHECK(!f.drv.ready());
    CHECK_EQ(f.rx_pool.available(), virtio::testing::rx_count);
    CHECK_EQ(f.dma.live, 0);
    CHECK_EQ(f.dma.live_static, 0);
    const auto again = f.drv.init(f.dev, f.dma, virtio::testing::net_dma_memory, f.rx_pool, {});
    CHECK(!again && again.error() == virtio::init_error::reset_timeout);
  }
}

TEST_CASE("virtio: an init on a running driver stops its device before it takes the next") {
  fixture f;
  REQUIRE(f.ok);
  sim_net_device next;
  alignas(64) static std::byte memory[driver::memory_needed(64)];
  fixed_buffer_pool<2048, 80> rx;
  REQUIRE(f.drv.init(next, f.dma, memory, rx, {.queue_size = 64}).has_value());
  CHECK(!f.dev.driver_ok()); // reset, so its buffers are the pool's again
  CHECK_EQ(f.rx_pool.available(), virtio::testing::rx_count);
  CHECK_EQ(f.dma.live_static, 1);
  // The new device's frames arrive, and it is the one that shutdown stops.
  const std::array<std::byte, 64> frame{};
  CHECK(next.deliver(frame));
  io::completion<std::size_t> got{};
  auto t = [](driver& d, lease l, io::completion<std::size_t>* out) -> task<void> {
    *out = co_await d.receive(std::move(l));
  };
  REQUIRE(f.run(t(f.drv, f.pool.try_acquire(), &got)));
  CHECK(got.status.has_value());
  got.buffer.reset();
  f.drv.shutdown();
  CHECK(!next.driver_ok());
  CHECK_EQ(rx.available(), 80u);
  CHECK_EQ(f.dma.live, 0);
  CHECK(next.violations.empty());
}

TEST_CASE("virtio: several pairs run again when init follows a device that needed a reset") {
  using pairs = virtio::net_device<sim_net_device, host_dma, 2>;
  sim_net_device::options two;
  two.pairs = 2;
  sim_net_device dev(two);
  host_dma dma;
  alignas(64) static std::byte memory[pairs::memory_needed(32)];
  fixed_buffer_pool<2048, 48> pools[2];
  pairs drv;
  REQUIRE(drv.init(dev, dma, memory, pools[0], {.queue_size = 32}).has_value());
  dev.enter_needs_reset();
  CHECK(drv.link_changed() == std::optional<bool>(false));
  CHECK(!drv.ready());
  REQUIRE(drv.init(dev, dma, memory, pools[0], {.queue_size = 32}).has_value());
  CHECK(drv.ready());
  REQUIRE(drv.queue(1).start(pools[1]).has_value());
  for (unsigned pair = 0; pair < 2; ++pair) {
    lease frame = pools[pair].try_acquire();
    (void)frame.append(64);
    const auto sent = io::testing::caught_from(
        [&] { CHECK(drv.queue(pair).try_transmit(std::move(frame)).has_value()); });
    CHECK(sent == io::testing::caught{});
  }
  CHECK_EQ(dev.sent.size(), 2u);
  drv.shutdown();
  CHECK_EQ(pools[1].available(), 48u);
  CHECK(dev.violations.empty());
}
