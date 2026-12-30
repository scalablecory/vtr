// web::serve with web::h3 and many clients: thousands that stay without a word, all of whom are
// still answered, and forged first datagrams, which keep nobody out.
#include "quic_crowd.hpp"

#include <memory>
#include <string>
#include <vector>
#include <vtr/coro/when_all_range.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/h3.hpp>

using namespace lamp_house;

namespace {

// Each has two handshakes to compute, the client's and the server's: 10,000 where that takes
// some 20 s, and else fewer, but more than one table of places holds.
#if defined(__clang__) && defined(__OPTIMIZE__)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer) ||                         \
    __has_feature(undefined_behavior_sanitizer)
constexpr std::size_t quiet_ones = 1'000;
#else
constexpr std::size_t quiet_ones = 10'000;
#endif
#else
constexpr std::size_t quiet_ones = 1'000;
#endif

std::vector<wanted> porch_only() { return {{"/porch"}}; }

struct crowded_scene : scene {
  std::unique_ptr<quic_crowd> in;
  std::vector<std::unique_ptr<quic_guest>> guests;
  std::size_t once = 0, twice = 0, asked = 0;
  std::uint16_t late = 0;
  time::duration took{};
  forged what{};
  std::size_t count = 0;
};
constexpr forged every_kind[] = {forged::opens, forged::closes, forged::opens_and_closes};

// Whether the server has the key that its clients know: it makes one when it starts.
task<void> meets(crowded_scene& on) {
  (void)co_await on.sleep(1_ms);
  on.in = std::make_unique<quic_crowd>(certificate_in(file_of(on.net)));
}

task<void> stay(crowded_scene& on) {
  co_await meets(on);
  io::cancel_source enough;
  std::vector<task<void>> all;
  auto comes = [](crowded_scene& of, std::size_t i, io::cancel_token stop) -> task<void> {
    (void)co_await of.sleep(time::microseconds(500) * static_cast<std::int64_t>(i));
    co_await of.guests[i]->run(of.net, 8080, stop);
  };
  for (std::size_t i = 0; i < quiet_ones; ++i) {
    on.guests.push_back(std::make_unique<quic_guest>(*on.in));
    on.guests.back()->ask();
    all.push_back(comes(on, i, enough.token()));
  }
  auto later = [](crowded_scene& of, io::cancel_source& over) -> task<void> {
    (void)co_await of.sleep(1_min);
    for (const auto& one : of.guests)
      of.once += one->answered();
    for (const auto& one : of.guests)
      one->ask();
    (void)co_await of.sleep(1_min);
    for (const auto& one : of.guests)
      of.twice += one->answered();
    over.request_cancel();
  };
  all.push_back(later(on, enough));
  co_await when_all(std::move(all));
  on.stop();
}

} // namespace

TEST_CASE("web server h3 many: thousands of quiet clients stay, and each is answered again") {
  crowded_scene at;
  play(at, stay, kept, web::h3{}, web::times{.silence = 1_h});
  CHECK_EQ(at.once, quiet_ones);
  CHECK_EQ(at.twice, 2 * quiet_ones);
}

TEST_CASE("web server h3 many: forged datagrams take no place from a client over TCP") {
  for (const forged what : every_kind)
    for (const std::size_t count : {std::size_t{4}, std::size_t{16}}) {
      crowded_scene at;
      at.what = what;
      at.count = count;
      play(
          at,
          [](crowded_scene& on) -> task<void> {
            co_await meets(on);
            on.asked = co_await send_forged(on.net, *on.in, on.count, on.what);
            secure_caller one(on.net);
            co_await one.connect();
            co_await one.say(get("/porch"));
            on.got.push_back(co_await one.hear());
            on.stop();
          },
          kept, web::h3{}, web::limits{.connections = 4});
      CHECK_EQ(at.asked, count - 4u); // four were let in
      REQUIRE(at.got.size() == 1u);
      CHECK(has(at.got[0], "200"));
    }
}

TEST_CASE("web server h3 many: nor from one over HTTP/3, who proves its address") {
  for (const forged what : every_kind) {
    crowded_scene at;
    at.what = what;
    play(
        at,
        [](crowded_scene& on) -> task<void> {
          co_await meets(on);
          on.asked = co_await send_forged(on.net, *on.in, 16, on.what);
          const time::instant from = on.net.loop().now();
          on.late = (co_await ask_over_quic(on.net, porch_only(), 5_s))[0].status;
          on.took = on.net.loop().now() - from;
          on.stop();
        },
        kept, web::h3{}, web::limits{.connections = 4});
    CHECK_EQ(at.asked, 12u); // those beyond the limit
    CHECK_EQ(at.late, 200);
    // For one that has closed nobody waits, and for a handshake until it is old enough.
    CHECK(at.took < (what == forged::opens ? time::seconds(2) : time::milliseconds(200)));
  }
}

TEST_CASE("web server h3 many: without a limit forged datagrams take the memory of 256 at most") {
  for (const forged what : every_kind) {
    crowded_scene at;
    at.what = what;
    play(
        at,
        [](crowded_scene& on) -> task<void> {
          co_await meets(on);
          on.asked = co_await send_forged(on.net, *on.in, 1'000, on.what);
          on.late = (co_await ask_over_quic(on.net, porch_only(), 5_s))[0].status;
          on.stop();
        },
        kept, web::h3{});
    CHECK_EQ(at.asked, 1'000u - web::detail::quic_places::most_unproven);
    CHECK_EQ(at.late, 200);
  }
}

TEST_CASE("web server h3 many: a client that thinks it is in, and gives its place to one over "
          "TCP, is told so") {
  crowded_scene at;
  play(
      at,
      [](crowded_scene& on) -> task<void> {
        co_await meets(on);
        half_open_guest first(on.net, *on.in), second(on.net, *on.in);
        co_await first.knock();
        co_await second.knock();
        CHECK(first.thinks_it_is_in());
        CHECK(second.thinks_it_is_in());
        secure_caller one(on.net);
        co_await one.connect();
        co_await first.hear();
        co_await second.hear();
        CHECK(first.was_told());
        CHECK(second.thinks_it_is_in()); // no more than one place was wanted
        on.stop();
      },
      kept, web::h3{}, web::limits{.connections = 2});
}

TEST_CASE("web server h3 many: and so is one that gives it to a client over HTTP/3") {
  crowded_scene at;
  play(
      at,
      [](crowded_scene& on) -> task<void> {
        co_await meets(on);
        half_open_guest first(on.net, *on.in);
        co_await first.knock();
        CHECK(first.thinks_it_is_in());
        on.late = (co_await ask_over_quic(on.net, porch_only(), 5_s))[0].status;
        co_await first.hear();
        CHECK(first.was_told());
        on.stop();
      },
      kept, web::h3{}, web::limits{.connections = 1});
  CHECK_EQ(at.late, 200);
}
