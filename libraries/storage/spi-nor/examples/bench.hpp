// A simulated flash chip on a simulated SPI bus, for the examples: 1 MiB, erased by 4 KiB, with
// the times that Winbond's data sheet gives. On a board there is a real bus in its place
// (spi_nor_pi.cpp).
#pragma once

#include <cstddef>
#include <utility>
#include <vector>
#include <vtr/exec/event_loop.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/spi/sim.hpp>
#include <vtr/spi_nor/device.hpp>
#include <vtr/spi_nor/testing/model.hpp>
#include <vtr/spi_nor/testing/sfdp_image.hpp>

struct bench {
  using bus_type = vtr::spi::sim::controller<1>;
  using chip_type = vtr::spi_nor::device<bus_type::device_type, vtr::paged_buffer_pool<>>;

  vtr::sim::world world; // its time passes at once
  vtr::sim::virtual_clock clock{world};
  vtr::exec::executor loop{vtr::time::clock_ref(clock)};
  bus_type bus;
  bus_type::device_type line = bus.attach({.max_hz = 50'000'000}).value();
  vtr::paged_buffer_pool<> buffers{vtr::spi_nor::whole_page_buffer};

  // The table that the chip answers with, and what it does.
  vtr::spi_nor::testing::sfdp_image table{{
      .bytes = 1 << 20,
      .erases = {{{.exponent = 12, .opcode = 0x20, .typical = {.count = 2, .unit = 1}}}},
  }};
  static constexpr vtr::spi_nor::duration_range erase{vtr::time::milliseconds(45),
                                                      vtr::time::milliseconds(400)};
  static constexpr vtr::spi_nor::part behaviour{
      .bytes = 1 << 20, .erases = {{{.bytes = 4096, .opcode = 0x20, .takes = erase}}}};
  std::vector<std::byte> cells = std::vector<std::byte>(1 << 20, std::byte{0xff});
  vtr::spi_nor::testing::model part{
      vtr::time::clock_ref(clock), cells, {.sfdp = table.bytes(), .chip = behaviour}};

  bench() { bus.connect(0, &part); }

  // The bus runs in the world's time.
  struct in_time {
    bench& on;
    bool poll() noexcept {
      on.bus.advance_to(on.world.now());
      return on.bus.poll();
    }
    [[nodiscard]] vtr::time::instant next_deadline() const noexcept { return on.bus.next_due(); }
  };
  void run(vtr::task<void> work) {
    in_time transfers{*this};
    vtr::exec::run(loop, std::move(work), world, transfers);
  }
};
