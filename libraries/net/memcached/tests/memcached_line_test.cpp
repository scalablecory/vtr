// When a line gives its server up. The test is its driver, and has its loop's clock: so the loop
// can come back late, as after a long computation, and the timers run before anything is read.
#include <algorithm>
#include <cstddef>
#include <span>
#include <string_view>
#include <vtr/exec/executor.hpp>
#include <vtr/memcached/config.hpp>
#include <vtr/memcached/detail/keeper.hpp>
#include <vtr/memcached/detail/line.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/time/time.hpp>

namespace {

using namespace vtr;
using namespace vtr::time;
using memcached::trouble;
using memcached::detail::line;

struct set_clock {
  instant is{};
  [[nodiscard]] instant now() const noexcept { return is; }
};

// A line whose calls wait for a second, and that is open unless told.
class driven_line {
public:
  explicit driven_line(bool opened = true) : on(*line::make(kept_)) {
    asks();
    if (opened)
      on.opened();
  }
  driven_line(const driven_line&) = delete;
  driven_line& operator=(const driven_line&) = delete;
  ~driven_line() { on.ended(); }

  // Asks one question, for which nobody waits.
  void asks() { VTR_ASSERT(on.send({.what = memcached::command::kind::alive}, {}, nullptr)); }
  void says(std::string_view text) {
    const auto room = on.room();
    VTR_ASSERT(room.size() >= text.size());
    std::ranges::copy(std::as_bytes(std::span(text)), room.data());
    (void)on.came(text.size());
  }
  void answers() { says("MN\r\n"); }
  // The loop does nothing for so long. Then its timers run, before anything else.
  void is_away(duration time) {
    clock_.is = clock_.is + time;
    (void)loop_.fire_timers();
  }
  // The loop runs all the time.
  void goes_on(duration time) {
    for (const instant end = clock_.is + time; clock_.is < end;)
      is_away(milliseconds(10));
  }
  [[nodiscard]] trouble last() const { return kept_.stats().last_trouble; }

private:
  set_clock clock_;
  exec::executor loop_{clock_};
  memcached::detail::keeper kept_{
      loop_,
      {.net = nullptr, .open = [](void*, line&) noexcept { return true; }, .tell = nullptr},
      {.address = "127.0.0.1", .within = seconds(1)}};

public:
  line& on;
};

} // namespace

TEST_CASE("memcached-line: a server that says nothing is given up a second after a call") {
  driven_line it;
  it.goes_on(milliseconds(1990));
  CHECK(!it.on.closing());
  it.goes_on(milliseconds(10));
  CHECK(it.on.closing());
  CHECK(it.last() == trouble::silent);
}

TEST_CASE("memcached-line: a server that is late with each answer, and gives them, is not silent") {
  driven_line it;
  for (int i = 1; i < 40; ++i)
    it.asks();
  for (int i = 0; i < 40; ++i) { // the last one waits for ten seconds
    it.goes_on(milliseconds(250));
    REQUIRE(!it.on.closing());
    it.answers();
  }
  CHECK(!it.on.is_busy());
  it.goes_on(seconds(10)); // it owes nothing
  CHECK(!it.on.closing());
}

TEST_CASE("memcached-line: nothing more is asked while the oldest answer is late by a second, and "
          "no get while it is late at all") {
  driven_line it;
  for (int i = 1; i < 12; ++i)
    it.asks();
  for (int i = 1; i <= 12; ++i) {
    it.goes_on(milliseconds(250));
    CHECK_EQ(it.on.is_late(), i >= 4);
    CHECK_EQ(it.on.is_quiet(), i >= 8); // from two seconds on, though it was heard just before
    it.answers();
  }
  CHECK(!it.on.is_quiet());
  CHECK(!it.on.is_late());
  it.asks();
  CHECK(!it.on.is_quiet());
  CHECK(!it.on.is_late());
}

TEST_CASE("memcached-line: a part of an answer does not keep the line") {
  driven_line it;
  it.says("M");
  it.goes_on(milliseconds(1500));
  it.says("N");
  it.goes_on(milliseconds(490));
  CHECK(!it.on.closing());
  it.goes_on(milliseconds(10));
  CHECK(it.on.closing());
}

TEST_CASE("memcached-line: an answer that came while the program computed is read first") {
  driven_line it;
  it.is_away(seconds(5));
  REQUIRE(!it.on.closing());
  it.answers();
  CHECK(!it.on.is_busy());
  it.asks(); // whose time begins anew
  it.goes_on(milliseconds(1990));
  CHECK(!it.on.closing());
  it.goes_on(milliseconds(10));
  CHECK(it.on.closing());
}

TEST_CASE("memcached-line: a silent server is given up half a second after a long computation") {
  driven_line it;
  it.is_away(seconds(5));
  it.goes_on(milliseconds(490));
  CHECK(!it.on.closing());
  it.goes_on(milliseconds(10));
  CHECK(it.on.closing());
  CHECK(it.last() == trouble::silent);
}

TEST_CASE(
    "memcached-line: a computation that begins when the line doubts already changes nothing") {
  driven_line it;
  it.goes_on(milliseconds(1600)); // since 1.5 s it doubts
  it.is_away(seconds(5));
  REQUIRE(!it.on.closing());
  it.answers();
  it.asks();
  it.goes_on(milliseconds(1600));
  it.is_away(seconds(5));
  it.goes_on(milliseconds(490));
  CHECK(!it.on.closing());
  it.goes_on(milliseconds(10));
  CHECK(it.on.closing());
}

TEST_CASE("memcached-line: a connection that opened while the program computed is used") {
  driven_line it(false);
  it.is_away(seconds(9));
  REQUIRE(!it.on.closing());
  it.on.opened();
  it.answers();
  CHECK(it.on.proven());

  driven_line other(false);
  other.goes_on(milliseconds(4990));
  CHECK(!other.on.closing());
  other.goes_on(milliseconds(10));
  CHECK(other.on.closing());
  CHECK(other.last() == trouble::nobody_answers);
}
