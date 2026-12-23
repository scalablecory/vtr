// spi_nor::device on the model of a part: the flash contract over several kinds of part, then
// programs and erases, how the part's failures are told, and its silences and long work.
// spi_nor_open_test.cpp has open().
#include <vtr/coro/when_all.hpp>
#include <vtr/flash/testing/contract.hpp>

#include "fixture.hpp"

using namespace vtr;
using namespace vtr::spi_nor;
using namespace vtr::spi_nor::testing;

namespace {

template <class Fixture>
void contract(const setup& s) {
  static_assert(flash::device<typename Fixture::device_type>);
  for (const char* name : flash::testing::case_names) {
    auto f = Fixture::opened(s);
    CHECK(flash::testing::case_applies<Fixture>(name));
    const auto r = flash::testing::run_case(*f, name);
    if (!r.ok())
      std::fprintf(stderr, "  flash contract case %s failed at line %d: %s\n", r.suite_case, r.line,
                   r.expr);
    CHECK(r.ok());
    CHECK(f->no_mistakes());
  }
}

// Failure flags as the part and the driver's table have them.
setup with_flags(failure_flags flags) {
  setup s;
  s.model.chip.failures = flags;
  if (flags == failure_flags::status_30h)
    s.model.id.manufacturer = 0x01;
  if (flags == failure_flags::status_82h)
    s.model.id.manufacturer = 0x34;
  if (flags == failure_flags::flag_status) {
    s.facts.busy_in_status = false;
    s.facts.busy_in_flags = true;
    s.model.busy_in_status = false;
  }
  return s;
}
constexpr failure_flags all_flags[] = {failure_flags::none, failure_flags::status_30h,
                                       failure_flags::status_82h, failure_flags::flag_status};

setup with_ecc() {
  setup s;
  s.model.ecc = ecc_rule::second_fails;
  s.driver.program_unit = 16;
  return s;
}

// --- the contract ----------------------------------------------------------------------------

TEST_CASE("spi_nor: the driver keeps the flash contract") { contract<fixture>({}); }
TEST_CASE("spi_nor: the driver keeps the flash contract, 16-byte units, the wider damage") {
  setup s = with_ecc();
  s.model.damage = flash::cut_damage::whole_page;
  contract<fixture>(s);
}
TEST_CASE("spi_nor: the driver keeps the flash contract, busy and failures in 70h") {
  contract<fixture>(with_flags(failure_flags::flag_status));
}
TEST_CASE("spi_nor: the driver keeps the flash contract with its smallest buffer") {
  contract<basic_fixture<min_buffer>>(with_ecc());
}

// --- what a part lets pass without a word ----------------------------------------------------

TEST_CASE("spi_nor: every page and every erase has a write enable of its own") {
  auto f = fixture::opened();
  CHECK(f->erase(0, 8192).completed);
  CHECK(f->program(0, 1024).completed);
  CHECK_EQ(f->chip.erases(), 2u);
  CHECK_EQ(f->chip.pages(), 4u);
  CHECK_EQ(f->chip.count(opcode::write_enable), 6u);
  CHECK(f->no_mistakes());
}

TEST_CASE("spi_nor: a program is split where the part's page ends") {
  auto f = fixture::opened();
  CHECK(f->erase(0, 4096).completed);
  CHECK(f->program(200, 100).completed);
  CHECK_EQ(f->chip.pages(), 2u);
  CHECK(f->cells(200, 100, ops::filler));
  CHECK(f->cells(0, 200, ones) && f->cells(300, 3796, ones));
  CHECK(f->no_mistakes());
}

TEST_CASE("spi_nor: a page of 512 bytes is programmed in two windows of the buffer") {
  setup s;
  s.facts.page_exponent = 9;
  s.model.chip.page = 512;
  auto f = fixture::opened(s);
  CHECK(f->erase(0, 4096).completed);
  CHECK(f->program(0, 1024).completed);
  CHECK_EQ(f->chip.pages(), 4u);
  CHECK(f->cells(0, 1024, ops::filler));
  CHECK(f->no_mistakes());
}

TEST_CASE("spi_nor: an erase uses the large units where they are aligned and fit") {
  auto f = fixture::opened();
  std::ranges::fill(f->media, std::byte{0});
  CHECK(f->erase(4096, 60 * 1024).completed);
  CHECK_EQ(f->chip.count(0x20), 7u);
  CHECK_EQ(f->chip.count(0x52), 1u);
  CHECK(f->cells(0, 4096, std::byte{0}) && f->cells(4096, 60 * 1024, ones));
  CHECK(f->erase(0, 65536).completed);
  CHECK_EQ(f->chip.count(0xd8), 1u);
  CHECK(f->no_mistakes());
}

TEST_CASE("spi_nor: a range protected with no bit to show it ends in a throw") {
  auto f = fixture::opened();
  CHECK(f->erase(0, 65536).completed);
  CHECK(f->program(8192, 256).completed);
  f->chip.protect(8192, 4096, 0);
  CHECK(!f->dev.read_only());
  CHECK(f->erase(4096, 8192).threw == part_failed);
  CHECK(f->cells(8192, 256, ops::filler));
  CHECK(f->program(8192 + 256, 16).threw == part_failed);
  CHECK_EQ(f->dev.stats().latch_left, 2u);
  CHECK(!f->chip.latch()); // cleared, or a stray command would find it
  CHECK(f->program(0, 256).completed);
  CHECK(f->no_mistakes());
}

TEST_CASE("spi_nor: protection that clears the latch passes for done: only a read shows it") {
  setup s;
  s.model.protected_clears_latch = true;
  auto f = fixture::opened(s);
  f->chip.protect(0, 4096, 0);
  CHECK(f->erase(0, 4096).completed);
  CHECK(!f->cells(0, 4096, ones));
}

TEST_CASE("spi_nor: a part that does not take the write enable is sent nothing") {
  auto f = fixture::opened();
  f->chip.power_down();
  CHECK(f->erase(0, 4096).threw == part_failed);
  CHECK(f->program(0, 16).threw == part_failed);
  CHECK_EQ(f->chip.count(0x20) + f->chip.count(0x02), 0u);
  CHECK_EQ(f->dev.stats().latch_refused, 2u);
  f->controller.stick_miso(false);
  CHECK(f->program(0, 16).threw == part_failed);
  f->controller.stick_miso(true);
  CHECK(f->program(0, 16).threw == part_failed);
  CHECK_EQ(f->chip.count(0x02), 0u);
}

TEST_CASE("spi_nor: units the part corrects errors over are programmed once") {
  setup s = with_ecc();
  auto f = basic_fixture<min_buffer>::opened(s); // whose room is no multiple of 16
  CHECK_EQ(f->dev.geometry().program_unit, 16u);
  CHECK(f->erase(0, 4096).completed);
  CHECK(f->program(16, 512).completed);
  CHECK(f->program(8, 16).threw == (caught{thrown::invalid_argument, errc::invalid_argument}));
  CHECK(f->cells(16, 512, ops::filler));
  CHECK(f->no_mistakes());
}

TEST_CASE("spi_nor: without the 16-byte unit two programs share one, and its correction goes") {
  setup s = with_ecc();
  s.model.ecc = ecc_rule::second_drops;
  s.driver.program_unit = 1;
  auto f = fixture::opened(s);
  CHECK(f->erase(0, 4096).completed);
  CHECK(f->program(0, 8).completed);
  CHECK(f->program(8, 8).completed);
  CHECK_EQ(f->chip.corrections_lost(), 1u);
}

// --- failures --------------------------------------------------------------------------------

TEST_CASE("spi_nor: a failure the part flags throws, and the next operation works") {
  for (const failure_flags flags : all_flags) {
    auto f = fixture::opened(with_flags(flags));
    CHECK(f->erase(0, 4096).completed);
    for (int round = 0; round < 2; ++round) {
      f->chip.fail_next(fault::flagged);
      CHECK(f->program(0, 256).threw == part_failed);
      CHECK(!f->chip.latch());
      CHECK(f->program(4096, 0).threw.kind == thrown::invalid_argument);
      f->chip.fail_next(fault::flagged);
      CHECK(f->erase(0, 4096).threw == part_failed);
      CHECK(f->erase(0, 4096).completed);
      CHECK(f->program(0, 256).completed);
      CHECK(f->cells(0, 256, ops::filler));
      CHECK(f->erase(0, 4096).completed);
    }
    const std::uint64_t told =
        flags == failure_flags::none ? f->dev.stats().latch_left : f->dev.stats().flagged;
    CHECK_EQ(told, 4u);
    CHECK(f->no_mistakes());
  }
}

TEST_CASE("spi_nor: a range the part says is protected throws read_only") {
  auto f = fixture::opened(with_flags(failure_flags::flag_status));
  CHECK(f->erase(0, 65536).completed);
  f->chip.protect(4096, 4096, 0);
  CHECK(f->erase(4096, 4096).threw == write_protected);
  CHECK(f->program(4096, 16).threw == write_protected);
  CHECK(f->erase(0, 4096).completed);
  CHECK(f->no_mistakes());
}

TEST_CASE("spi_nor: bits 5 and 6 are no failure on a part that has none") {
  setup s;
  s.driver.protection_bits = 0;
  auto f = fixture::opened(s);
  f->chip.protect(0, 0, 0x60);
  CHECK(f->erase(0, 4096).completed);
  CHECK(f->program(0, 16).completed);
}

TEST_CASE("spi_nor: a failure that the part does not tell passes for done") {
  auto f = fixture::opened();
  f->chip.fail_next(fault::silent);
  CHECK(f->erase(0, 4096).completed);
  CHECK(!f->cells(0, 4096, ones));
}

TEST_CASE("spi_nor: a latch that is seen to clear after the busy bit is no failure") {
  setup s;
  s.model.latch_late = true;
  auto f = fixture::opened(s);
  CHECK(f->erase(0, 4096).completed);
  CHECK(f->program(0, 256).completed);
  CHECK_EQ(f->dev.stats().latch_left, 0u);
}

TEST_CASE("spi_nor: with QEMU's part the check of the latch has to be off") {
  setup s;
  s.model.like_qemu = true;
  auto f = fixture::opened(s);
  CHECK(f->erase(0, 4096).threw == part_failed);
  s.driver.clears_write_latch = false;
  auto g = fixture::opened(s);
  CHECK(g->erase(0, 4096).completed);
  CHECK(g->program(200, 300).completed);
  CHECK(g->cells(200, 300, ops::filler));
  g->chip.fail_next(fault::ignored); // and what the driver then misses
  CHECK(g->erase(0, 4096).completed);
  CHECK(g->cells(200, 300, ops::filler));
}

TEST_CASE("spi_nor: a failure of the bus is thrown with its code") {
  auto f = fixture::opened();
  CHECK(f->erase(0, 4096).completed);
  f->controller.fail_next(spi::error::fault, 3);
  CHECK(f->read(0, 16).threw == part_failed);
  f->controller.fail_next(spi::error::timeout);
  CHECK(f->program(0, 16).threw == stays_busy);
  CHECK(f->read(0, 16).completed);
  CHECK_EQ(f->bounce.available(), 4u);
}

TEST_CASE("spi_nor: a bus failure at any transaction of a program or erase leaves the rest sound") {
  for (unsigned at = 0; at < 5; ++at) { // 06h, 05h, 02h, 70h, 05h
    auto f = fixture::opened(with_flags(failure_flags::flag_status));
    CHECK(f->erase(0, 8192).completed);
    f->fail_transaction(at);
    CHECK(f->program(0, 256).threw == part_failed);
    CHECK_EQ(f->buffers_free(), 12u);
    CHECK(f->erase(0, 4096).completed);
    CHECK(f->program(0, 256).completed);
    CHECK(f->cells(0, 256, ops::filler));
    CHECK(f->no_mistakes());
  }
}

// --- long work -------------------------------------------------------------------------------

TEST_CASE("spi_nor: work as long as the table's most is waited for") {
  for (const failure_flags flags : {failure_flags::none, failure_flags::flag_status}) {
    auto f = fixture::opened(with_flags(flags));
    f->chip.set_pace(pace::most);
    CHECK(f->erase(0, 65536).completed);
    CHECK(f->program(0, 1024).completed);
    CHECK(f->cells(0, 1024, ops::filler));
    CHECK(f->no_mistakes());
  }
}

TEST_CASE("spi_nor: work past the most throws, and the part is left alone until it is ready") {
  for (const failure_flags flags : {failure_flags::none, failure_flags::flag_status}) {
    auto f = fixture::opened(with_flags(flags));
    f->chip.set_pace(pace::longer);
    const time::instant start = f->world.now();
    CHECK(f->erase(0, 4096).threw == stays_busy);
    const time::duration took = f->world.now() - start;
    CHECK(took >= time::milliseconds(384) && took < time::milliseconds(400));
    CHECK(f->read(0, 16).threw == stays_busy);
    CHECK(f->program(8192, 16).threw == stays_busy);
    CHECK_EQ(f->chip.count(opcode::write_enable), 1u);
    CHECK_EQ(f->dev.stats().timeouts, 3u);
    f->world.wait(start + time::milliseconds(800));
    f->chip.set_pace(pace::typical);
    CHECK(f->read(0, 16).completed);
    CHECK(f->cells(0, 4096, ones));
    CHECK(f->no_mistakes());
  }
}

TEST_CASE("spi_nor: work that fails after its caller was told of the time is not the next one's") {
  for (const failure_flags flags : all_flags) {
    auto f = fixture::opened(with_flags(flags));
    f->chip.set_pace(pace::longer);
    f->chip.fail_next(fault::flagged);
    CHECK(f->erase(0, 4096).threw == stays_busy);
    f->world.wait(f->world.now() + time::seconds(1));
    f->chip.set_pace(pace::typical);
    CHECK(f->read(8192, 16).completed);
    CHECK(!f->chip.latch());
    CHECK(f->erase(0, 4096).completed);
    CHECK(f->no_mistakes());
  }
}

TEST_CASE("spi_nor: a destroyed operation's work is waited for by the next one") {
  auto f = fixture::opened();
  CHECK(f->erase(0, 8192).completed);
  {
    ops::ending e;
    task<void> abandoned = ops::program_into(*f, 0, ops::filled(*f, 512), {}, e);
    abandoned.handle().resume();
    REQUIRE(f->turn_until([&] { return f->chip.busy(); }));
  }
  CHECK_EQ(f->buffers_free(), 12u);
  CHECK(f->read(4096, 16).completed);
  CHECK(f->erase(0, 4096).completed);
  CHECK(f->no_mistakes());
}

TEST_CASE("spi_nor: a cancellation takes effect after the piece under way") {
  auto f = fixture::opened();
  CHECK(f->erase(0, 4096).completed);
  io::cancel_source source;
  ops::ending e;
  REQUIRE(f->run([](fixture& fx, io::cancel_source& s, ops::ending& out) -> task<void> {
    co_await when_all(ops::program_into(fx, 0, ops::filled(fx, 1024), s.token(), out),
                      [](fixture& inner, io::cancel_source& src) -> task<void> {
                        co_await inner.ex.sleep_for(time::microseconds(400));
                        src.request_cancel();
                      }(fx, s));
  }(*f, source, e)));
  CHECK(e.canceled);
  CHECK_EQ(f->chip.pages(), 2u);
  CHECK(!f->chip.busy());
  CHECK(f->no_mistakes());
}

TEST_CASE("spi_nor: a read during a long erase waits for one unit of it") {
  auto f = fixture::opened();
  const time::instant start = f->world.now();
  time::instant read_at{};
  ops::ending erased, got;
  REQUIRE(f->run([](fixture& fx, ops::ending& a, ops::ending& b, time::instant& at) -> task<void> {
    co_await when_all(ops::erase_into(fx, 4096, 7 * 4096, {}, a),
                      [](fixture& inner, ops::ending& out, time::instant& when) -> task<void> {
                        co_await ops::read_into(inner, 0, 16, inner.buffer(), {}, out);
                        when = inner.world.now();
                      }(fx, b, at));
  }(*f, erased, got, read_at)));
  CHECK(erased.completed && got.completed);
  CHECK(read_at - start < time::milliseconds(60));
}

TEST_CASE("spi_nor: with no buffer left an operation says so at once") {
  auto f = fixture::opened();
  std::vector<lease> held;
  for (int i = 0; i < 4; ++i)
    held.push_back(f->bounce.try_acquire());
  const auto both = [](fixture& fx, bool& ok) -> task<void> {
    const auto erased = co_await fx.dev.erase(0, 4096);
    auto programmed = co_await fx.dev.program(0, ops::filled(fx, 16));
    auto got = co_await fx.dev.read(0, 16, fx.buffer());
    const auto opened = co_await fx.dev.open();
    ok = !erased && erased.error() == io::error::no_buffer_space && !programmed.status &&
         programmed.status.error() == io::error::no_buffer_space &&
         programmed.buffer.size() == 16 && !got.status &&
         got.status.error() == io::error::no_buffer_space && !got.buffer.empty() && !opened &&
         opened.error() == io::error::no_buffer_space;
  };
  bool ok = false;
  REQUIRE(f->run(both(*f, ok)));
  CHECK(ok);
  held.clear();
  CHECK(f->erase(0, 4096).completed);
}

} // namespace
