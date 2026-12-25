// io::link_change over a card that is scripted by the time, on a clock that jumps to the end of
// each wait.
#include <coroutine>
#include <cstdint>
#include <expected>
#include <optional>
#include <utility>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/link_change.hpp>
#include <vtr/io/testing/thrown.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using io::testing::thrown;

namespace {

using time::milliseconds;

struct jumping_time {
  struct deadline {
    deadline(jumping_time&, io::cancel_source&, time::instant) noexcept {}
  };
  struct sleep {
    bool await_ready() noexcept { return true; }
    void await_suspend(std::coroutine_handle<>) noexcept {}
    io::outcome<void> await_resume() noexcept {
      if (stop.requested())
        return std::unexpected(io::error::canceled);
      return {};
    }
    io::cancel_token stop;
  };
  [[nodiscard]] time::instant now() const noexcept { return at; }
  sleep sleep_until(time::instant until, io::cancel_token stop) noexcept {
    ++sleeps;
    REQUIRE(sleeps < 1000);
    at = until;
    if (stop_after == sleeps)
      source.request_cancel();
    return {stop};
  }

  time::instant at{};
  int sleeps = 0, stop_after = -1;
  io::cancel_source source;
};
static_assert(io::timer_service<jumping_time>);

// A card whose cable changes, and which goes away, at given times.
struct scripted_card {
  jumping_time* time;
  time::instant cable{}, gone = time::instant::max();
  bool in = false, there = true;

  std::optional<bool> link_changed() noexcept {
    if (time->at >= gone) {
      there = false;
      return std::exchange(in, false) ? std::optional(false) : std::nullopt;
    }
    if (time->at < cable)
      return std::nullopt;
    cable = time::instant::max();
    in = !in;
    return in;
  }
  [[nodiscard]] bool ready() const noexcept { return there; }
};
static_assert(io::link_device<scripted_card>);

struct ended {
  std::optional<io::result<bool>> news{};
  std::optional<vtr::errc> code{};
  thrown kind = thrown::none;
};
task<void> wait(scripted_card& card, jumping_time& time, io::cancel_token stop, ended& out) {
  try {
    out.news = co_await io::link_change(card, time, stop);
  } catch (const vtr::failure& e) {
    out.code = e.code();
    out.kind = io::testing::kind_of(e);
  }
}
ended change(scripted_card& card, jumping_time& time) {
  ended how;
  start_detached(wait(card, time, time.source.token(), how));
  return how;
}

} // namespace

TEST_CASE("link_change: gives the next change, after at most a quarter of a second") {
  jumping_time time;
  scripted_card card{.time = &time, .cable = time::instant{} + milliseconds(900)};
  ended how = change(card, time);
  REQUIRE(how.news.has_value() && how.news->has_value());
  CHECK(**how.news);
  CHECK(time.at == time::instant{} + milliseconds(1000));
  card.cable = time.at; // it is out again: known at once
  how = change(card, time);
  REQUIRE(how.news.has_value() && how.news->has_value());
  CHECK(!**how.news);
  CHECK_EQ(time.sleeps, 4);
}

TEST_CASE("link_change: a stop is canceled, and looks no more") {
  jumping_time time;
  time.stop_after = 3;
  scripted_card card{.time = &time, .cable = time::instant::max()};
  const ended how = change(card, time);
  REQUIRE(how.news.has_value());
  REQUIRE(!*how.news);
  CHECK(how.news->error() == io::error::canceled);
  CHECK_EQ(time.sleeps, 3);
}

TEST_CASE("link_change: a card that is gone throws, though its cable went with it") {
  for (const bool in : {true, false}) {
    jumping_time time;
    scripted_card card{.time = &time,
                       .cable = time::instant::max(),
                       .gone = time::instant{} + milliseconds(600),
                       .in = in};
    const ended how = change(card, time);
    CHECK(!how.news);
    CHECK(how.code == io::error::io_failure);
    CHECK(how.kind == thrown::io_failure);
    CHECK(time.at == time::instant{} + milliseconds(750));
  }
}
