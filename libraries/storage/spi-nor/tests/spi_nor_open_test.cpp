// spi_nor::device::open() on the model of a part: parts that are silent, busy, asleep or in a
// mode someone left them in, tables that are missing or wrong, and large parts; then the
// model's own answers to what the driver never sends.
#include "fixture.hpp"

#include "known_parts.hpp"

using namespace vtr;
using namespace vtr::spi_nor;
using namespace vtr::spi_nor::testing;

namespace {

TEST_CASE("spi_nor: open finds the part, its identity and its geometry") {
  fixture f;
  CHECK_EQ(f.dev.geometry().bytes, 0u);
  CHECK(f.read(0, 1).threw == not_open);
  CHECK(f.program(0, 1).threw == not_open);
  CHECK(f.erase(0, 4096).threw == not_open);
  CHECK(f.open().completed);
  CHECK(f.dev.geometry() == (flash::geometry{64 * 1024, 1, 4096, 256}));
  CHECK(f.dev.id() == (jedec_id{0xef, {0x40, 0x18}}));
  CHECK(f.dev.table() == sfdp_status::ready);
  CHECK(!f.dev.read_only());
  CHECK(f.no_mistakes());
}

TEST_CASE("spi_nor: a bus that reads all ones or all zeros is no part, and soon") {
  for (const bool level : {false, true}) {
    fixture f;
    f.controller.stick_miso(level);
    CHECK(f.open().threw == silent_part);
    CHECK(f.world.now() < time::instant{} + time::milliseconds(20));
    CHECK_EQ(f.dev.geometry().bytes, 0u);
    CHECK(f.read(0, 1).threw == not_open);
    f.controller.unstick_miso();
    CHECK(f.open().completed); // it can be tried again
  }
}

TEST_CASE("spi_nor: a part in power-down is woken") {
  fixture f;
  f.chip.power_down();
  CHECK(f.open().completed);
  CHECK(f.erase(0, 4096).completed);
}

TEST_CASE("spi_nor: a part in the middle of an erase is waited for, and not disturbed") {
  for (const bool in_status : {true, false}) {
    setup s;
    s.model.busy_in_status = in_status;
    if (!in_status) {
      s.model.chip.failures = failure_flags::flag_status;
      s.facts.busy_in_status = false;
      s.facts.busy_in_flags = true;
    }
    fixture f(s);
    f.chip.be_busy(time::milliseconds(300));
    CHECK(f.open().completed);
    CHECK(f.world.now() >= time::instant{} + time::milliseconds(300));
    CHECK_EQ(f.chip.mistakes().resets_while_busy, 0u);
    CHECK(f.erase(0, 4096).completed);
    CHECK(f.program(0, 256).completed);
  }
}

TEST_CASE("spi_nor: a part that stays busy ends open at its limit") {
  for (const bool in_status : {true, false}) {
    setup s;
    s.model.busy_in_status = in_status;
    s.driver.open_limit = time::milliseconds(700);
    fixture f(s);
    f.chip.stick();
    f.chip.be_busy({});
    CHECK(f.open().threw == stays_busy);
    const time::duration took = f.world.now() - time::instant{};
    CHECK(took >= time::milliseconds(700) && took < time::milliseconds(710));
    CHECK_EQ(f.dev.geometry().bytes, 0u);
  }
}

TEST_CASE("spi_nor: a part with no table, or one that cannot be used, is refused") {
  setup none;
  none.no_table = true;
  fixture f(none);
  CHECK(f.open().threw == not_usable);
  CHECK(f.dev.table() == sfdp_status::no_table);
  CHECK_EQ(f.dev.geometry().bytes, 0u);
  CHECK_EQ(f.dev.id().manufacturer, 0xef);

  setup wrong;
  wrong.facts.erases[0].exponent = 33;
  fixture g(wrong);
  CHECK(g.open().threw == not_usable);
  CHECK(g.dev.table() == sfdp_status::malformed);
}

TEST_CASE("spi_nor: a board supplies the part that has no table, and corrects a size") {
  setup s;
  s.no_table = true;
  s.driver.correct = [](const jedec_id& id, part& chip) noexcept {
    if (id == jedec_id{0xef, {0x40, 0x18}} && chip.bytes == 0)
      chip = small_part;
  };
  auto f = fixture::opened(s);
  CHECK_EQ(f->dev.geometry().bytes, 65536u);
  CHECK(f->erase(0, 65536).completed);

  setup larger; // the table claims twice what is there
  larger.facts.bytes = 128 * 1024;
  larger.driver.correct = [](const jedec_id&, part& chip) noexcept { chip.bytes = 65536; };
  auto g = fixture::opened(larger);
  CHECK_EQ(g->dev.geometry().bytes, 65536u);

  setup broken;
  broken.driver.correct = [](const jedec_id&, part& chip) noexcept { chip.page = 100; };
  fixture h(broken);
  CHECK(h.open().threw == not_usable);
}

TEST_CASE("spi_nor: a part with a protection bit set opens for reading only") {
  setup s;
  fixture f(s);
  f.chip.protect(0, 4096, 0x04);
  CHECK(f.open().completed);
  CHECK(f.dev.read_only());
  CHECK(f.read(0, 16).completed);
  CHECK(f.erase(8192, 4096).threw == write_protected);
  CHECK(f.program(8192, 16).threw == write_protected);
  CHECK_EQ(f.chip.count(opcode::write_enable), 0u);
  f.chip.protect(0, 0, 0);
  CHECK(f.open().completed);
  CHECK(!f.dev.read_only());
}

TEST_CASE("spi_nor: bit 5 alone protects nothing on the part whose sheet says so, no other") {
  struct {
    jedec_id id;
    bool free;
  } const parts[] = {{{0xef, {0x40, 0x18}}, true},   // W25Q128JV
                     {{0xef, {0x70, 0x18}}, true},   // the same, the other ordering code
                     {{0xef, {0x40, 0x19}}, false},  // the next larger one
                     {{0xc2, {0x40, 0x18}}, false}}; // another maker's
  for (const auto& [id, free] : parts) {
    setup s;
    s.model.id = id;
    auto f = std::make_unique<fixture>(s);
    f->chip.protect(0, 0, 0x20);
    CHECK(f->open().completed);
    CHECK_EQ(f->dev.read_only(), !free);
    CHECK_EQ(int{f->dev.protection()}, 0x20); // shown, whatever it means
    CHECK_EQ(f->erase(0, 4096).completed, free);
    f->chip.protect(0, 4096, 0x24); // beside another bit it only says which end
    CHECK(f->open().completed);
    CHECK(f->dev.read_only());
    CHECK_EQ(int{f->dev.protection()}, 0x24);
  }
  setup knows; // a caller that looked bit 5 up for its part
  knows.model.id.manufacturer = 0xc2;
  knows.driver.protection_bits = 0x1c;
  fixture g(knows);
  g.chip.protect(0, 0, 0x20);
  CHECK(g.open().completed);
  CHECK(!g.dev.read_only());
}

TEST_CASE("spi_nor: failure flags left from before are cleared at open, and protect nothing") {
  for (const failure_flags flags : {failure_flags::status_30h, failure_flags::status_82h}) {
    setup s;
    s.model.chip.failures = flags;
    s.model.id.manufacturer = flags == failure_flags::status_30h ? 0x01 : 0x34;
    fixture f(s);
    f.chip.set_flags(0x60, 0);
    CHECK(f.open().completed);
    CHECK(!f.dev.read_only());
    f.chip.fail_next(fault::flagged);
    CHECK(f.erase(0, 4096).threw == part_failed);
    CHECK_EQ(f.dev.stats().flagged, 1u);
  }
  setup s;
  s.model.chip.failures = failure_flags::flag_status;
  s.facts.busy_in_status = false;
  s.facts.busy_in_flags = true;
  fixture f(s);
  f.chip.set_flags(0, 0x30);
  CHECK(f.open().completed);
  CHECK(f.erase(0, 4096).completed);
}

// --- parts over 16 MiB -----------------------------------------------------------------------

constexpr std::uint64_t large_bytes = 32 * mib;

setup large(std::uint8_t enter_four) {
  setup s;
  s.facts.bytes = large_bytes;
  s.facts.enter_four = enter_four;
  s.model.chip.bytes = large_bytes;
  return s;
}

// Works at both ends of the array, where three address bytes would meet the same place.
void check_both_ends(fixture& f) {
  constexpr std::uint64_t high = large_bytes - 4096;
  CHECK(f.erase(high, 4096).completed);
  CHECK(f.erase(high - three_byte_reach, 4096).completed);
  CHECK(f.program(high, 256).completed);
  CHECK(f.cells(high, 256, ops::filler));
  CHECK(f.cells(high - three_byte_reach, 4096, ones));
  std::vector<std::byte> got;
  REQUIRE(f.run([](fixture& fx, std::uint64_t at, std::vector<std::byte>& out) -> task<void> {
    auto done = co_await fx.dev.read(at, 256, fx.buffer());
    out.assign(done.buffer.bytes().begin(), done.buffer.bytes().end());
  }(f, high, got)));
  CHECK(got == std::vector<std::byte>(256, ops::filler));
  CHECK(f.no_mistakes());
}

TEST_CASE("spi_nor: a 32 MiB part with opcodes for four bytes, by table and by convention") {
  setup by_table = large(0);
  by_table.facts.address_code = 1;
  by_table.facts.instruction_table = true;
  for (const setup& s : {by_table, large(0xa9)}) {
    auto f = fixture::opened(s);
    CHECK_EQ(f->chip.count(opcode::enter_four_mode), 0u);
    check_both_ends(*f);
    f->chip.set_four_mode(true); // changes nothing for these
    check_both_ends(*f);
  }
}

TEST_CASE("spi_nor: a 32 MiB part with a mode for four bytes, with and without the latch") {
  auto f = fixture::opened(large(0x01));
  CHECK(f->chip.four_mode());
  check_both_ends(*f);
  setup s = large(0x02);
  s.model.four_mode_needs_latch = true;
  auto g = fixture::opened(s);
  CHECK(g->chip.four_mode());
  check_both_ends(*g);
}

TEST_CASE("spi_nor: a 32 MiB part with no way to four address bytes is refused") {
  fixture f(large(0));
  CHECK(f.open().threw == not_usable);
  CHECK(f.dev.table() == sfdp_status::ready);
}

TEST_CASE("spi_nor: a mode left on is left when three address bytes are used") {
  setup s;
  s.facts.address_code = 1;
  fixture f(s);
  f.chip.set_four_mode(true);
  CHECK(f.open().completed);
  CHECK(!f.chip.four_mode());
  CHECK(f.erase(4096, 4096).completed);
  CHECK(f.program(4096, 256).completed);
  CHECK(f.cells(4096, 256, ops::filler));
  CHECK(f.no_mistakes());
}

// --- the configuration -----------------------------------------------------------------------

caught construct(const device_config& config) {
  sim::world world;
  sim::virtual_clock clock{world};
  exec::executor ex{time::clock_ref(clock)};
  fixture::controller_type controller;
  auto line = *controller.attach({.max_hz = 1'000'000});
  fixed_buffer_pool<320, 1> bounce;
  try {
    const fixture::device_type* volatile made = nullptr;
    fixed_buffer_pool<320, 4> buffers;
    const fixture::device_type dev(ex, line, buffers, config);
    made = &dev;
    (void)made;
  } catch (const vtr::failure& failed) {
    return {io::testing::kind_of(failed), failed.code()};
  }
  return {};
}

TEST_CASE("spi_nor: a configuration that cannot work is refused when the driver is made") {
  constexpr caught refused{thrown::invalid_argument, errc::invalid_argument};
  CHECK(construct({}) == caught{});
  CHECK(construct({.program_unit = 0}) == refused);
  CHECK(construct({.program_unit = 3}) == refused);
  CHECK(construct({.open_limit = {}}) == refused);
}

TEST_CASE("spi_nor: a program unit larger than a page or than the buffer's room is refused") {
  setup s;
  s.driver.program_unit = 512;
  fixture f(s);
  CHECK(f.open().threw == not_usable);
  s.driver.program_unit = 128;
  basic_fixture<min_buffer> g(s);
  CHECK(g.open().threw == not_usable);
  s.driver.program_unit = 64;
  basic_fixture<min_buffer> h(s);
  CHECK(h.open().completed);
}

TEST_CASE("spi_nor: a bus failure at any transaction of open leaves no geometry, then it works") {
  for (unsigned at = 0; at < 9; ++at) { // ABh, 05h, 9Fh, three of 5Ah, 05h, 04h, 05h
    fixture f;
    f.fail_transaction(at);
    CHECK(f.open().threw == part_failed);
    CHECK_EQ(f.dev.geometry().bytes, 0u);
    CHECK_EQ(f.buffers_free(), 12u);
    CHECK(f.open().completed);
    CHECK(f.erase(0, 4096).completed);
  }
}

TEST_CASE("spi_nor: open can be canceled before it starts") {
  fixture f;
  io::cancel_source source;
  source.request_cancel();
  CHECK(f.open(source.token()).canceled);
  CHECK_EQ(f.controller.transactions(), 0u);
}

// --- the model alone -------------------------------------------------------------------------

struct bare {
  sim::world world;
  sim::virtual_clock clock{world};
  std::vector<std::byte> media = std::vector<std::byte>(65536);
  model chip;
  explicit bare(model_config config = {.chip = small_part})
      : chip(time::clock_ref(clock), media, config) {}
  std::vector<int> send(std::initializer_list<int> bytes, std::size_t more = 0) {
    std::vector<int> out;
    chip.select({}, 0);
    for (const int b : bytes)
      out.push_back(static_cast<int>(chip.exchange(static_cast<std::uint32_t>(b))));
    for (std::size_t i = 0; i < more; ++i)
      out.push_back(static_cast<int>(chip.exchange(0)));
    chip.deselect();
    return out;
  }
  void wait(time::duration length) { world.wait(world.now() + length); }
};

TEST_CASE("spi_nor model: a reset during an erase damages it, and the part is deaf for a time") {
  bare b;
  b.send({0x06});
  b.send({0x20, 0, 0, 0});
  CHECK(b.chip.busy());
  b.send({0x66});
  b.send({0x99});
  CHECK_EQ(b.chip.mistakes().resets_while_busy, 1u);
  CHECK(!std::ranges::all_of(std::span(b.media).first(4096),
                             [](std::byte cell) { return cell == std::byte{0xff}; }));
  CHECK_EQ(b.send({0x9f}, 1)[1], 0xff);
  b.wait(time::microseconds(31));
  CHECK_EQ(b.send({0x9f}, 1)[1], 0xef);
  b.send({0x99}); // without 66h before it: nothing
  CHECK_EQ(b.send({0x9f}, 1)[1], 0xef);
}

TEST_CASE("spi_nor model: a program wraps in its page, and only its last bytes count") {
  bare b;
  std::ranges::fill(b.media, std::byte{0xff});
  b.send({0x06});
  b.send({0x02, 0, 0, 0xfe, 1, 2, 3, 4});
  CHECK(b.media[0xfe] == std::byte{1} && b.media[0xff] == std::byte{2});
  CHECK(b.media[0] == std::byte{3} && b.media[1] == std::byte{4});
  CHECK(b.media[0x100] == std::byte{0xff});
  CHECK_EQ(b.chip.mistakes().page_overruns, 1u);
}

TEST_CASE("spi_nor model: more than a page replaces what was sent first") {
  bare b;
  std::ranges::fill(b.media, std::byte{0xff});
  b.send({0x06});
  b.chip.select({}, 0);
  for (const std::uint32_t sent : {0x02u, 0u, 0u, 0u})
    (void)b.chip.exchange(sent);
  for (int i = 0; i < 256; ++i)
    (void)b.chip.exchange(0x0f);
  (void)b.chip.exchange(0xf0);
  b.chip.deselect();
  CHECK(b.media[0] == std::byte{0xf0} && b.media[1] == std::byte{0x0f});
}

TEST_CASE("spi_nor model: a command cut short does nothing and keeps the latch") {
  bare b;
  b.send({0x06});
  b.send({0x02, 0, 0, 0});
  b.send({0x20, 0, 0});
  CHECK_EQ(b.chip.mistakes().short_commands, 2u);
  CHECK(b.chip.latch() && !b.chip.busy());
}

TEST_CASE("spi_nor model: a part with no array, or with pages it has no room for, is not valid") {
  model_config config{.chip = small_part};
  CHECK(config.valid());
  config.chip.page = 2 * model_config::largest_page;
  CHECK(!config.valid());
  config.chip.page = 100;
  CHECK(!config.valid());
  CHECK(!model_config{}.valid());
}

TEST_CASE("spi_nor model: each mistake is counted") {
  bare b;
  b.send({0x77});
  b.send({0x20, 0, 0, 0});
  b.send({0x06});
  b.send({0x20, 0, 0x01, 0});
  b.send({0x03, 0, 0, 0}, 1);
  b.wait(time::seconds(1));
  CHECK_EQ(static_cast<int>(b.media[0]), 0xff);
  for (int i = 0; i < 2; ++i) {
    b.send({0x06});
    b.send({0x02, 0, 0, 0, 0});
    b.wait(time::seconds(1));
  }
  b.send({0x03, 1, 0, 0}, 1);
  const model_mistakes want{.unknown = 1,
                            .while_busy = 1,
                            .without_latch = 1,
                            .misaligned_erases = 1,
                            .double_programs = 1,
                            .outside = 1};
  CHECK(b.chip.mistakes() == want);
}

TEST_CASE("spi_nor model: a status read shows the time it starts, then the time it ends") {
  bare b;
  b.send({0x06});
  b.send({0x20, 0, 0, 0});
  b.chip.select({}, 0);
  b.wait(time::milliseconds(48));
  (void)b.chip.exchange(0x05);
  CHECK_EQ(b.chip.exchange(0), 0x03u);
  CHECK_EQ(b.chip.exchange(0), 0x00u);
  b.chip.deselect();
}

} // namespace
