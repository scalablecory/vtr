// flash: the request checks, the contract suite over the memory device in several
// geometries, and what the memory device adds for its users' tests: unspecified ranges,
// power cuts with both damages, mistakes counted, a part that fails or stays busy.
#include <vtr/coro/detached.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/flash/memory_device.hpp>
#include <vtr/flash/testing/contract.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/sim/world.hpp>
#include <vtr/testing/testing.hpp>

#include <vector>

using namespace vtr;
using flash::unit_state;
using io::testing::caught;
using io::testing::thrown;
namespace ops = flash::testing;

namespace {

constexpr std::uint32_t erase_units = 8;

struct fixture {
  explicit fixture(flash::memory_config c = {})
      : config(c), media(std::size_t{erase_units} * c.erase_unit),
        units(media.size() / c.program_unit), dev(ex, media, units, c) {}
  fixture(const fixture&) = delete;
  fixture& operator=(const fixture&) = delete;

  flash::memory_config config;
  sim::world world;
  sim::virtual_clock clock{world};
  exec::executor ex{time::clock_ref(clock)};
  std::vector<std::byte> media;
  std::vector<unit_state> units;
  flash::memory_device dev;
  fixed_buffer_pool<1024, 8> buffers;

  using device_type = flash::memory_device;
  device_type& device() { return dev; }
  lease buffer() { return buffers.try_acquire(); }
  std::size_t buffers_free() { return buffers.available(); }
  void cut_at(unsigned step) { dev.cut_at(step); }
  bool powered() { return dev.powered(); }
  void power_on() { dev.power_on(); }
  void stick() { dev.stick(); }
  void unstick() { dev.unstick(); }

  bool turn_once() {
    bool progress = ex.fire_timers() > 0;
    progress |= ex.run_ready(64) > 0;
    if (progress)
      return true;
    if (ex.next_timer() == time::instant::max())
      return false;
    world.wait(ex.next_timer());
    return true;
  }
  bool run(task<void> t) {
    struct hook_t : detached_hook {
      bool done = false;
    } hook;
    hook.on_done = [](detached_hook* h) noexcept { static_cast<hook_t*>(h)->done = true; };
    start_detached(std::move(t), &hook);
    for (int turns = 0; !hook.done; ++turns)
      if (turns > 5'000'000 || !turn_once())
        return false;
    return true;
  }

  ops::ending erase(std::uint64_t offset, std::uint64_t bytes) {
    ops::ending e;
    REQUIRE(run(ops::erase_into(*this, offset, bytes, {}, e)));
    return e;
  }
  ops::ending program(std::uint64_t offset, std::uint32_t bytes) {
    ops::ending e;
    REQUIRE(run(ops::program_into(*this, offset, ops::filled(*this, bytes), {}, e)));
    return e;
  }
  static task<void> read_task(fixture& f, std::uint64_t offset, std::uint32_t n,
                              std::vector<std::byte>& out) {
    auto got = co_await f.dev.read(offset, n, f.buffer());
    out.assign(got.buffer.bytes().begin(), got.buffer.bytes().end());
  }
  static task<void> try_read(fixture& f, std::uint64_t offset, std::uint32_t n,
                             std::vector<std::byte>& out, bool& failed) {
    try {
      co_await read_task(f, offset, n, out);
    } catch (const failure& e) {
      failed = e.is(errc::io_failure);
    }
  }
  std::vector<std::byte> read(std::uint64_t offset, std::uint32_t n) {
    std::vector<std::byte> out;
    REQUIRE(run(read_task(*this, offset, n, out)));
    return out;
  }
  // Every unit of the range is in state `s`.
  bool all(std::uint64_t offset, std::uint64_t bytes, unit_state s) {
    for (std::uint64_t at = offset; at < offset + bytes; at += config.program_unit)
      if (dev.state_of(at) != s)
        return false;
    return true;
  }
};

void contract(flash::memory_config c) {
  for (const char* name : flash::testing::case_names) {
    fixture f(c);
    CHECK(flash::testing::case_applies<fixture>(name));
    const auto r = flash::testing::run_case(f, name);
    if (!r.ok())
      std::fprintf(stderr, "  flash contract case %s failed at line %d: %s\n", r.suite_case, r.line,
                   r.expr);
    CHECK(r.ok());
    CHECK_EQ(f.dev.stats().unerased_programs, 0u);
    CHECK_EQ(f.dev.stats().forbidden_overlaps, 0u);
  }
}

constexpr caught bad_argument{thrown::invalid_argument, errc::invalid_argument};
constexpr caught no_power{thrown::io_failure, errc::not_connected};
constexpr caught timed_out{thrown::io_failure, errc::timed_out};

// --- the checks ------------------------------------------------------------------------------

TEST_CASE("flash: a geometry has power-of-two units that divide the device") {
  using flash::geometry;
  CHECK(geometry{4096, 1, 4096}.valid());
  CHECK(geometry{3 * 4096, 256, 4096}.valid());
  CHECK(geometry{4096, 4096, 4096}.valid());
  CHECK(!geometry{}.valid());
  CHECK(!geometry{0, 1, 4096}.valid());
  CHECK(!geometry{4096, 0, 4096}.valid());
  CHECK(!geometry{4096, 3, 4096}.valid());
  CHECK(!geometry{12288, 1, 12288}.valid());
  CHECK(!geometry{4096 + 1, 1, 4096}.valid());
  CHECK(!geometry{8192, 8192, 4096}.valid());
  CHECK(geometry{8192, 16, 4096, 4096}.valid());
  CHECK(!geometry{8192, 16, 4096, 8192}.valid());
  CHECK(!geometry{8192, 16, 4096, 48}.valid());
}

TEST_CASE("flash: the memory device says its page when a cut damages all of it") {
  fixture whole({.damage = flash::cut_damage::whole_page});
  CHECK_EQ(whole.dev.geometry().page, 256u);
  fixture own({.damage = flash::cut_damage::own_range});
  CHECK_EQ(own.dev.geometry().page, 0u);
}

TEST_CASE("flash: with unspecified_fails some of what a cut damaged cannot be read") {
  using flash::unspecified_reads;
  for (const auto how : {unspecified_reads::vary, unspecified_reads::settle_at_start}) {
    fixture f({.program_unit = 16, .unspecified = how, .unspecified_fails = true});
    CHECK(f.erase(0, 4096).completed);
    CHECK(f.program(0, 128).completed);
    f.dev.cut_at(0);
    CHECK(f.program(128, 32).threw == no_power);
    const auto reads = [&](std::uint64_t offset, std::uint32_t n) {
      std::vector<std::byte> out;
      bool failed = false;
      REQUIRE(f.run(fixture::try_read(f, offset, n, out, failed)));
      return !failed && out.size() == n;
    };
    unsigned failures = 0, changes = 0;
    for (int start = 0; start < 32; ++start) {
      f.power_on();
      const bool first = reads(135, 1), again = reads(135, 1);
      failures += !first;
      changes += first != again;
      if (how == unspecified_reads::settle_at_start) {
        CHECK(first == again);
        CHECK(reads(120, 16) == first); // a read that ends in the unit fails with it
      }
      CHECK(reads(0, 128));
      CHECK(reads(160, 64));
    }
    CHECK(failures > 4 && failures < 28);
    CHECK((changes > 4) == (how == unspecified_reads::vary));
    CHECK_EQ(f.buffers_free(), 8u);
    CHECK(f.erase(0, 4096).completed);
    for (int i = 0; i < 16; ++i)
      CHECK(reads(128, 32));
  }
}

TEST_CASE("flash: a range past the device is refused where its end would wrap") {
  constexpr flash::geometry g{8 * 4096, 16, 4096};
  CHECK(flash::check_erase(g, 4096, 7 * 4096).has_value());
  CHECK(!flash::check_erase(g, 4096, 8 * 4096).has_value());
  CHECK(!flash::check_erase(g, 4096, ~std::uint64_t{0} - 4095).has_value());
  CHECK(!flash::check_erase(g, ~std::uint64_t{0} - 4095, 4096).has_value());
  CHECK(!flash::check_erase(g, 0, 16).has_value());
}

// --- the contract ----------------------------------------------------------------------------

TEST_CASE("flash: the memory device keeps the contract, one-byte units") { contract({}); }
TEST_CASE("flash: the memory device keeps the contract, 16-byte units") {
  contract({.program_unit = 16});
}
TEST_CASE("flash: the memory device keeps the contract, whole pages as units") {
  contract({.program_unit = 256});
}
TEST_CASE("flash: the memory device keeps the contract, one size for all units") {
  contract({.program_unit = 256, .erase_unit = 256});
}

// The suite puts a completed unit right before the pages it cuts, in a page of its own.
TEST_CASE("flash: the memory device keeps the contract, the wider damage") {
  contract({.program_unit = 16, .damage = flash::cut_damage::whole_page});
}

struct no_hooks {
  fixture inner;
  using device_type = flash::memory_device;
  device_type& device() { return inner.dev; }
  lease buffer() { return inner.buffer(); }
  std::size_t buffers_free() { return inner.buffers_free(); }
  bool run(task<void> t) { return inner.run(std::move(t)); }
};
TEST_CASE("flash: a contract case the fixture has no hook for does not pass") {
  no_hooks f;
  CHECK(!flash::testing::case_applies<no_hooks>("power_cuts"));
  CHECK(!flash::testing::case_applies<no_hooks>("stays_busy"));
  CHECK(flash::testing::case_applies<no_hooks>("concurrent"));
  CHECK(!flash::testing::run_case(f, "power_cuts").ok());
  CHECK(!flash::testing::run_case(f, "stays_busy").ok());
  CHECK(!flash::testing::run_case(f, "no such case").ok());
  CHECK(flash::testing::run_case(f, "program_read").ok());
}

// --- unspecified ranges ----------------------------------------------------------------------

TEST_CASE("flash: a new part is unspecified, and reads differently, until it is erased") {
  fixture f;
  CHECK(f.read(0, 256) != f.read(0, 256));
  CHECK(f.erase(0, 4096).completed);
  CHECK(f.read(0, 256) == std::vector<std::byte>(256, std::byte{0xff}));
  CHECK(f.read(4096, 256) != f.read(4096, 256));
}

TEST_CASE("flash: cells that settle at a start read the same until the next one") {
  fixture f({.program_unit = 16, .unspecified = flash::unspecified_reads::settle_at_start});
  const auto first = f.read(0, 1024);
  CHECK(f.read(0, 1024) == first);
  CHECK(f.read(8, 24) == std::vector(first.begin() + 8, first.begin() + 32)); // any range
  f.power_on();
  const auto second = f.read(0, 1024);
  CHECK(second != first);
  CHECK(f.read(0, 1024) == second);
  CHECK(f.erase(0, 4096).completed);
  CHECK(f.read(0, 1024) == std::vector<std::byte>(1024, std::byte{0xff}));
}

TEST_CASE("flash: a unit programmed twice is unspecified and counted") {
  fixture f({.program_unit = 16});
  CHECK(f.erase(0, 4096).completed);
  CHECK(f.program(0, 64).completed);
  CHECK_EQ(f.dev.stats().unerased_programs, 0u);
  CHECK(f.program(32, 64).completed);
  CHECK_EQ(f.dev.stats().unerased_programs, 2u);
  CHECK(f.all(0, 32, unit_state::programmed));
  CHECK(f.all(32, 32, unit_state::unspecified));
  CHECK(f.all(64, 32, unit_state::programmed));
  CHECK(f.program(32, 16).completed); // unspecified until an erase, not until a program
  CHECK(f.all(32, 16, unit_state::unspecified));
}

TEST_CASE("flash: a canceled program is unspecified in its whole range, done pages too") {
  fixture f;
  CHECK(f.erase(0, 4096).completed);
  io::cancel_source src;
  ops::ending e;
  REQUIRE(f.run([](fixture& fx, io::cancel_source& s, ops::ending& out) -> task<void> {
    co_await when_all(ops::program_into(fx, 0, ops::filled(fx, 1024), s.token(), out),
                      [](fixture& fxt, io::cancel_source& source) -> task<void> {
                        co_await fxt.ex.sleep_for(fxt.config.page_time * 3 / 2);
                        source.request_cancel();
                      }(fx, s));
  }(f, src, e)));
  CHECK(e.canceled);
  CHECK_EQ(f.dev.stats().pages, 2u); // the page the part was working on is waited for
  CHECK(f.all(0, 1024, unit_state::unspecified));
  CHECK(f.all(1024, 3072, unit_state::erased));
}

TEST_CASE("flash: a canceled wait for the turn changes nothing") {
  fixture f;
  CHECK(f.erase(0, 8192).completed);
  io::cancel_source src;
  ops::ending first, second;
  REQUIRE(
      f.run([](fixture& fx, io::cancel_source& s, ops::ending& a, ops::ending& b) -> task<void> {
        co_await when_all(ops::program_into(fx, 0, ops::filled(fx, 256), {}, a),
                          ops::program_into(fx, 4096, ops::filled(fx, 256), s.token(), b),
                          ops::cancel_now(s));
      }(f, src, first, second)));
  CHECK(first.completed);
  CHECK(second.canceled);
  CHECK_EQ(f.dev.stats().pages, 1u);
  CHECK(f.all(4096, 4096, unit_state::erased));
}

TEST_CASE("flash: a destroyed operation leaves its range unspecified and the turn free") {
  fixture f;
  CHECK(f.erase(0, 4096).completed);
  {
    ops::ending e;
    task<void> abandoned = ops::program_into(f, 0, ops::filled(f, 512), {}, e);
    abandoned.handle().resume(); // runs until the first page's sleep
    CHECK_EQ(f.buffers.available(), 7u);
  }
  CHECK_EQ(f.buffers.available(), 8u);
  CHECK(f.all(0, 512, unit_state::unspecified));
  CHECK(f.all(512, 512, unit_state::erased));
  CHECK(f.program(1024, 16).completed);
}

// --- turns -----------------------------------------------------------------------------------

TEST_CASE("flash: a program is one piece for each page it touches") {
  fixture f;
  CHECK(f.erase(0, 4096).completed);
  CHECK(f.program(200, 100).completed);
  CHECK_EQ(f.dev.stats().pages, 2u);
  CHECK(f.program(512, 256).completed);
  CHECK_EQ(f.dev.stats().pages, 3u);
}

TEST_CASE("flash: a read during a long erase waits for one unit of it") {
  fixture f;
  CHECK(f.erase(0, 4096).completed);
  const time::instant start = f.world.now();
  time::instant read_at{}, erased_at{};
  REQUIRE(f.run([](fixture& fx, time::instant& r, time::instant& e) -> task<void> {
    co_await when_all(
        [](fixture& fxt, time::instant& at) -> task<void> {
          (void)co_await fxt.dev.erase(4096, 4 * 4096);
          at = fxt.world.now();
        }(fx, e),
        [](fixture& fxt, time::instant& at) -> task<void> {
          (void)co_await fxt.dev.read(0, 16, fxt.buffer());
          at = fxt.world.now();
        }(fx, r));
  }(f, read_at, erased_at)));
  CHECK((read_at - start) == f.config.erase_time);
  CHECK((erased_at - start) == f.config.erase_time * 4);
}

TEST_CASE("flash: operations in flight on the same bytes are counted, two reads are not") {
  fixture f({.read_time = time::microseconds(5)}); // so that the two reads are in flight together
  CHECK(f.erase(0, 8192).completed);
  const auto together = [&f](auto a, auto b) {
    REQUIRE(f.run([](auto x, auto y) -> task<void> {
      co_await when_all(std::move(x), std::move(y));
    }(std::move(a), std::move(b))));
    return f.dev.stats().forbidden_overlaps;
  };
  ops::ending a, b;
  CHECK_EQ(together(ops::read_into(f, 0, 64, f.buffer(), {}, a),
                    ops::read_into(f, 0, 64, f.buffer(), {}, b)),
           0u);
  CHECK_EQ(together(ops::program_into(f, 0, ops::filled(f, 64), {}, a),
                    ops::read_into(f, 64, 64, f.buffer(), {}, b)),
           0u);
  CHECK_EQ(together(ops::program_into(f, 128, ops::filled(f, 64), {}, a),
                    ops::read_into(f, 191, 64, f.buffer(), {}, b)),
           1u);
  CHECK_EQ(together(ops::erase_into(f, 4096, 4096, {}, a),
                    ops::read_into(f, 8191, 1, f.buffer(), {}, b)),
           2u);
}

// --- power cuts ------------------------------------------------------------------------------

TEST_CASE("flash: a cut during a page leaves the program's range unspecified") {
  fixture f({.program_unit = 16});
  CHECK(f.erase(0, 4096).completed);
  CHECK(f.program(0, 128).completed);
  f.dev.cut_at(2); // the second page
  CHECK(f.program(128, 256).threw == no_power);
  CHECK(!f.dev.powered());
  CHECK(f.erase(0, 4096).threw == no_power);
  f.dev.power_on();
  CHECK(f.all(0, 128, unit_state::programmed));
  CHECK(f.all(128, 256, unit_state::unspecified));
  CHECK(f.all(384, 4096 - 384, unit_state::erased));
  CHECK_EQ(f.dev.stats().cuts, 1u);
}

TEST_CASE("flash: the wider damage takes the rest of the page being programmed") {
  fixture f({.program_unit = 16, .damage = flash::cut_damage::whole_page});
  CHECK(f.erase(0, 4096).completed);
  CHECK(f.program(0, 256 + 32).completed); // a page, and two units of the next
  f.dev.cut_at(0);
  CHECK(f.program(256 + 32, 16).threw == no_power);
  f.dev.power_on();
  CHECK(f.all(0, 256, unit_state::programmed));
  CHECK(f.all(256, 256, unit_state::unspecified));
  CHECK(f.all(512, 4096 - 512, unit_state::erased));
}

TEST_CASE("flash: a cut right after an operation's last piece leaves it done") {
  fixture f;
  CHECK(f.erase(0, 4096).completed);
  f.dev.cut_at(1);
  CHECK(f.program(0, 64).threw == no_power);
  f.dev.power_on();
  CHECK(f.all(0, 64, unit_state::programmed));
  CHECK(f.read(0, 64) == std::vector<std::byte>(64, std::byte{0x3c}));
  f.dev.cut_at(1);
  CHECK(f.erase(0, 4096).threw == no_power);
  f.dev.power_on();
  CHECK(f.all(0, 4096, unit_state::erased));
}

TEST_CASE("flash: a cut between two pieces leaves the whole operation unspecified") {
  fixture f;
  CHECK(f.erase(0, 4 * 4096).completed);
  f.dev.cut_at(1);
  CHECK(f.erase(0, 2 * 4096).threw == no_power);
  f.dev.power_on();
  CHECK(f.all(0, 2 * 4096, unit_state::unspecified));
  CHECK(f.all(2 * 4096, 2 * 4096, unit_state::erased));
}

TEST_CASE("flash: power_on forgets a cut that has not happened") {
  fixture f;
  f.dev.cut_at(0);
  f.dev.power_on();
  CHECK(f.erase(0, 4096).completed);
}

TEST_CASE("flash: a device made again over the storage has what the last one left") {
  fixture f;
  CHECK(f.erase(0, 4096).completed);
  CHECK(f.program(0, 16).completed);
  flash::memory_device again(f.ex, f.media, f.units, f.config);
  CHECK(again.state_of(0) == unit_state::programmed);
  CHECK(again.state_of(16) == unit_state::erased);
  CHECK(again.state_of(4096) == unit_state::unspecified);
}

// --- failures --------------------------------------------------------------------------------

TEST_CASE("flash: a failed piece throws once and leaves its range unspecified") {
  fixture f;
  CHECK(f.erase(0, 4096).completed);
  f.dev.fail_next();
  CHECK(f.program(0, 16).threw == (caught{thrown::io_failure, errc::io_failure}));
  CHECK(f.all(0, 16, unit_state::unspecified));
  CHECK(f.all(16, 4080, unit_state::erased));
  CHECK(f.erase(0, 4096).completed);
}

TEST_CASE("flash: a stuck part costs one busy_limit, and the next operations none") {
  fixture f;
  CHECK(f.erase(0, 4096).completed);
  f.dev.stick();
  const time::instant start = f.world.now();
  CHECK(f.erase(0, 4096).threw == timed_out);
  CHECK((f.world.now() - start) == f.config.busy_limit);
  CHECK(f.program(4096, 16).threw == timed_out);
  CHECK((f.world.now() - start) == f.config.busy_limit);
  CHECK(f.all(0, 4096, unit_state::unspecified));
  f.dev.unstick();
  CHECK(f.erase(0, 4096).completed);
}

TEST_CASE("flash: a read-only device reads, and refuses programs and erases") {
  fixture f({.read_only = true});
  constexpr caught read_only{thrown::state_conflict, errc::read_only};
  CHECK(f.program(0, 16).threw == read_only);
  CHECK(f.erase(0, 4096).threw == read_only);
  CHECK_EQ(f.read(0, 16).size(), 16u);
}

TEST_CASE("flash: a configuration or storage that does not fit is refused") {
  fixture f;
  const auto make = [&f](std::size_t bytes, std::size_t units, flash::memory_config c) {
    return io::testing::caught_from([&] {
      flash::memory_device d(f.ex, std::span(f.media).first(bytes), std::span(f.units).first(units),
                             c);
    });
  };
  CHECK(make(8192, 8192, {}) == caught{});
  CHECK(make(8192, 8191, {}) == bad_argument);
  CHECK(make(8191, 8191, {}) == bad_argument);
  CHECK(make(0, 0, {}) == bad_argument);
  CHECK(make(8192, 8192, {.page = 8192}) == bad_argument);
  CHECK(make(8192, 16, {.program_unit = 512}) == bad_argument); // over the page
  CHECK(make(8192, 8192, {.erase_unit = 3000}) == bad_argument);
  CHECK(make(8192, 8192, {.busy_limit = {}}) == bad_argument);
}

} // namespace
