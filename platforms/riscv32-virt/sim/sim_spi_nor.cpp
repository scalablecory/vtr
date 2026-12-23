// The simulated twin of the rv_spi_nor_demo image (demo/spi_nor_demo.cpp): the same checks
// (demo/flash_check.hpp) over the same drivers, hal/sifive on its register model and
// libraries/storage/spi-nor on its model of a part, with the table and the size of the part
// QEMU's sifive_u has. One run has a part that behaves as a real one, with the driver's check
// of the write enable latch on; one has a part as QEMU's, with the check off, as in the image.
//
// What it does not cover: the image's reset, its console and its idle wait
// (rv_spi_nor_sifive_u_qemu does).
#include "flash_check.hpp"

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <string>
#include <vector>
#include <vtr/coro/detached.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/sifive/spi.hpp>
#include <vtr/sifive/testing/spi_model.hpp>
#include <vtr/spi_nor/device.hpp>
#include <vtr/spi_nor/testing/model.hpp>
#include <vtr/spi_nor/testing/sfdp_image.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;

namespace {

std::string serial; // what the image would print
void print(const char* fmt, ...) noexcept __attribute__((format(printf, 1, 2)));
void print(const char* fmt, ...) noexcept {
  char line[256];
  va_list ap;
  va_start(ap, fmt);
  std::vsnprintf(line, sizeof line, fmt, ap);
  va_end(ap);
  serial += line;
}

constexpr std::uint32_t input_hz = 500'000'000;
constexpr std::uint64_t part_bytes = 32ull << 20;

// The board: the flash full of old data, as qemu_run.py's --flash-check makes it.
struct twin {
  explicit twin(bool as_qemu)
      : media(part_bytes, flash_demo::old_data), block(input_hz, 1),
        chip(time::clock_ref(block.clock), media, part(as_qemu)) {
    block.connect(0, chip);
    serial.clear();
  }

  spi_nor::testing::model_config part(bool as_qemu) {
    const spi_nor::duration_range program{time::microseconds(200), time::milliseconds(1)};
    const spi_nor::duration_range erase{time::milliseconds(48), time::milliseconds(300)};
    spi_nor::testing::model_config config;
    config.id = {0x9d, {0x70, 0x19}};
    config.sfdp = table.bytes();
    config.chip.bytes = part_bytes;
    config.chip.page_takes = program;
    config.chip.erases[0] = {4096, 0x20, 0x21, erase};
    config.like_qemu = as_qemu;
    return config;
  }

  bool run(spi_nor::device_config config) {
    exec::executor ex{time::clock_ref(block.clock)};
    sifive::spi_controller controller(block.registers.bus(), block.clock,
                                      {.input_hz = input_hz, .flash_interface = true});
    auto line = controller.attach({.max_hz = 50'000'000});
    REQUIRE(line.has_value());
    fixed_buffer_pool<512, 1> bounce;
    fixed_buffer_pool<1024, 1> pool;
    spi_nor::device device(ex, *line, bounce, config);
    struct hook_t : detached_hook {
      bool done = false;
    } hook;
    hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
    bool ok = false;
    start_detached(flash_demo::run(device, pool, &print, ok), &hook);
    while (!hook.done) {
      bool progress = ex.fire_timers() > 0;
      progress |= ex.run_ready(16) > 0;
      progress |= controller.poll();
      if (progress)
        continue;
      const time::instant next =
          std::min({block.next_due(), controller.next_due(), ex.next_timer()});
      REQUIRE(next != time::instant::max());
      block.advance_to(next);
    }
    return ok;
  }

  // What nor_flash.py expects of the image's file.
  [[nodiscard]] bool flash_is_as_expected() const {
    std::vector<std::byte> want(part_bytes, flash_demo::old_data);
    for (const std::uint32_t sector : flash_demo::sectors) {
      std::fill_n(want.begin() + sector, flash_demo::sector_bytes, flash_demo::erased);
      for (std::uint32_t i = 0; i < flash_demo::data_bytes; ++i)
        want[sector + flash_demo::data_at + i] = flash_demo::data_byte(sector, i);
    }
    return media == want;
  }

  // As the QEMU part's own table (QEMU hw/block/m25p80_sfdp.c).
  spi_nor::testing::sfdp_image table{{
      .bytes = part_bytes,
      .erases = {{{12, 0x20, {2, 1}, 0}, {15, 0x52, {9, 1}, 0}, {16, 0xd8, {18, 1}, 0}, {}}},
      .enter_four = 0xa9,
  }};
  std::vector<std::byte> media;
  sifive::testing::spi_model block;
  spi_nor::testing::model chip;
};

constexpr const char* expected = "flash: part 9d 70 19, 32768 KiB, erased by 4096\n"
                                 "flash: 0x10000 erased, programmed and read back: ok\n"
                                 "flash: 0x1235000 erased, programmed and read back: ok\n"
                                 "flash demo ok\n";

} // namespace

TEST_CASE("rv spi nor: the image's checks pass on a part that behaves as a real one") {
  twin board(false);
  CHECK(board.run({}));
  CHECK_EQ(serial, std::string(expected));
  CHECK(board.flash_is_as_expected());
  CHECK(board.chip.mistakes() == spi_nor::testing::model_mistakes{});
  CHECK_EQ(board.block.violations, 0u);
}

TEST_CASE("rv spi nor: a part as QEMU's needs the latch check off, as the image has it") {
  {
    twin board(true);
    CHECK(board.run({.clears_write_latch = false}));
    CHECK_EQ(serial, std::string(expected));
    CHECK(board.flash_is_as_expected());
  }
  twin board(true);
  CHECK(!board.run({}));
  CHECK(serial.ends_with("flash demo FAILED\n"));
}
