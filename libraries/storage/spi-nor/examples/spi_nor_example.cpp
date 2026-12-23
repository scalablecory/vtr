// spi-nor example: a flash part opened over an SPI bus, erased, programmed and read back.
// The bus and the part are the simulated ones, in virtual time; on a board, `line` comes
// from the board's SPI controller and the rest is the same.
#include <algorithm>
#include <cstdio>
#include <vtr/coro/detached.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/spi/sim.hpp>
#include <vtr/spi_nor/device.hpp>
#include <vtr/spi_nor/testing/model.hpp>
#include <vtr/spi_nor/testing/sfdp_image.hpp>

using namespace vtr;

namespace {

using controller = spi::sim::controller<1>;
using bounce_pool = fixed_buffer_pool<320, 1>; // spi_nor::whole_page_buffer, rounded up

// What an application does with a part.
template <flash::device Flash>
task<bool> keep_text(Flash& flash, buffer_pool& pool) {
  constexpr std::string_view text = "kept without power";
  const flash::geometry size = flash.geometry();
  (void)co_await flash.erase(0, size.erase_unit); // throws when the part fails

  lease data = pool.try_acquire();
  std::ranges::copy(std::as_bytes(std::span(text)), data.append(text.size()).begin());
  auto wrote = co_await flash.program(256, std::move(data));

  wrote.buffer.clear();
  auto got = co_await flash.read(256, text.size(), std::move(wrote.buffer));
  const bool same = std::ranges::equal(got.buffer.bytes(), std::as_bytes(std::span(text)));
  co_return same;
}

task<void> run(spi_nor::device<controller::device_type, bounce_pool>& part, buffer_pool& pool,
               bool& ok) {
  try {
    (void)co_await part.open(); // finds out what part it is
    std::printf("spi_nor: part %02x %02x %02x, %u KiB, erased by %u\n", part.id().manufacturer,
                part.id().type[0], part.id().type[1],
                static_cast<unsigned>(part.geometry().bytes / 1024), part.geometry().erase_unit);
    ok = co_await keep_text(part, pool);
  } catch (const vtr::failure& failed) {
    std::printf("spi_nor: %s\n", failed.what());
  }
}

} // namespace

int main() {
  sim::world world;
  sim::virtual_clock clock{world};
  exec::executor ex{time::clock_ref(clock)};

  // The part: 64 KiB with a table that says so.
  static std::array<std::byte, 65536> media;
  const spi_nor::testing::sfdp_image table({
      .bytes = media.size(),
      .erases = {{{12, 0x20, {2, 1}}, {15, 0x52, {9, 1}}, {}, {}}},
  });
  const time::duration erase = time::milliseconds(48);
  spi_nor::testing::model chip(
      time::clock_ref(clock), media,
      {.sfdp = table.bytes(),
       .chip = {.bytes = media.size(), .erases = {{{4096, 0x20, 0, {erase, erase}}, {}, {}, {}}}}});
  controller bus;
  bus.connect(0, &chip);
  auto line = bus.attach({.max_hz = 50'000'000});

  bounce_pool bounce;
  fixed_buffer_pool<256, 1> pool;
  spi_nor::device part(ex, *line, bounce);
  struct hook_t : detached_hook {
    bool done = false;
  } hook;
  hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
  bool ok = false;
  start_detached(run(part, pool, ok), &hook);
  while (!hook.done) {
    bus.advance_to(world.now());
    bool progress = bus.poll();
    progress |= ex.fire_timers() > 0;
    progress |= ex.run_ready(16) > 0;
    if (!progress)
      world.wait(std::min(ex.next_timer(), bus.next_due()));
  }
  std::printf("spi_nor: %s\n", ok ? "read back what was programmed" : "failed");
  return ok ? 0 : 1;
}
