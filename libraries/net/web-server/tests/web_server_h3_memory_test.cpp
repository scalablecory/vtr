// web::serve with web::h3 when the default pool refuses blocks at any step of a connection of
// HTTP/3, from its first datagram on: at most that connection is lost, no handler outlives it, and
// the next client is answered.
#include "quic_crowd.hpp"

#include <new>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/allocators/testing/refuse_nth.hpp>
#include <vtr/net/testing/made_up_cores.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/h3.hpp>

using namespace lamp_house;
using refused_frames::refuse_nth;

namespace {

// More steps than any request here has.
constexpr std::size_t too_many_steps = 400;

struct short_scene : scene {
  std::string path;
  std::size_t which, count;
  bool reached = false; // that many blocks were asked for
  std::uint16_t status = 0, after = 0;
  short_scene(std::string_view what, std::size_t n, std::size_t how_many)
      : path(what), which(n), count(how_many) {}
};
std::vector<wanted> just(const std::string& path) { return {{path}}; }

task<void> ask(short_scene& on) {
  (void)co_await on.sleep(1_ms);
  {
    std::optional<refuse_nth> refusal;
    try {
      const std::vector<wanted> one = just(on.path);
      refusal.emplace(on.which, on.count);
      const auto got = co_await ask_over_quic(on.net, one, 5_s);
      on.status = got[0].status;
    } catch (const vtr::out_of_space&) { // the client's own part
    } catch (const std::bad_alloc&) {
    }
    if (refusal)
      on.reached = refusal->refused() != 0;
  }
  // Behind all that a handler waits for: one that outlived its connection would come back now.
  (void)co_await on.sleep(3_s);
  CHECK_EQ(on.home.thinking, 0);
  const auto after = co_await ask_over_quic(on.net, just("/porch"), 5_s);
  on.after = after[0].status;
  on.stop();
}

void refuses_each(std::size_t count) {
  for (const std::string_view path : {"/porch", "/think"}) {
    int answered = 0, refused = 0;
    std::size_t n = 1;
    for (bool more = true; more; ++n) {
      REQUIRE(n < too_many_steps);
      short_scene at(path, n, count);
      play(at, ask, kept, web::h3{});
      more = at.reached;
      CHECK_EQ(at.after, 200);
      answered += at.status == 200 ? 1 : 0;
      refused += at.status == 503 ? 1 : 0;
    }
    CHECK(n > 5);
    CHECK(answered >= 1);
    if (count == 1) // else there is no memory to say so
      CHECK(refused >= 1);
  }
}

// With one place, which a handshake over QUIC has, one more comes over TCP.
struct one_place : scene {
  std::size_t which = 0;
  bool reached = false, taken = false, closed = false, told = false;
};
task<void> comes_over_tcp(one_place& on) {
  (void)co_await on.sleep(1_ms);
  quic_crowd in(certificate_in(file_of(on.net)));
  half_open_guest first(on.net, in);
  co_await first.knock();
  REQUIRE(first.thinks_it_is_in());
  caller second(on.net);
  {
    refuse_nth refusal(on.which);
    try {
      on.taken = co_await second.connect();
      if (on.taken)
        (void)co_await second.hear(5_ms);
      on.closed = second.closed;
    } catch (const vtr::failure&) {
    } catch (const std::bad_alloc&) {
    }
    on.reached = refusal.refused() != 0;
  }
  co_await first.hear();
  on.told = first.was_told();
  on.stop();
}

// On two cores with one place for both: a client over TCP for whom a block is refused, and then
// one over QUIC.
struct empty_house {};
std::string_view its_porch(const empty_house&) { return "off"; }
struct small_api : web::routes<web::get<"/porch", its_porch>> {};
struct one_place_of_all : scene {
  std::size_t which = 0;
  bool reached = false;
  std::uint16_t after = 0;
};
task<void> loses_a_block(one_place_of_all& on) {
  (void)co_await on.sleep(5_ms);
  {
    // It sends nothing: a client's TLS cannot do without memory at its end.
    caller one(on.net);
    refuse_nth refusal(on.which);
    try {
      if (co_await one.connect())
        (void)co_await one.hear(5_ms);
    } catch (const vtr::failure&) {
    } catch (const std::bad_alloc&) {
    }
    on.reached = refusal.refused() != 0;
  }
  (void)co_await on.sleep(1_s);
  const auto after = co_await ask_over_quic(on.net, just("/porch"), 5_s);
  on.after = after[0].status;
  on.net.press_ctrl_c();
}

} // namespace

TEST_CASE("web server h3: on several cores no refused block of a client over TCP costs a place") {
  const empty_house home;
  std::size_t n = 1;
  for (bool more = true; more; ++n) {
    REQUIRE(n < too_many_steps);
    one_place_of_all at;
    at.which = n;
    net::testing::made_up_cores cores(at.net, 2);
    REQUIRE(at.net.loop().spawn(loses_a_block(at)));
    cores.run(
        [](auto& net, auto& all) {
          return web::serve<small_api>(net, all, kept, web::h3{}, web::limits{.connections = 1});
        },
        home);
    more = at.reached;
    CHECK_EQ(at.after, 200);
  }
  CHECK(n > 5);
}

TEST_CASE("web server h3: a handshake keeps its place when there is no memory for who would get "
          "it") {
  int spared = 0, gave_way = 0;
  std::size_t n = 1;
  for (bool more = true; more; ++n) {
    REQUIRE(n < too_many_steps);
    one_place at;
    at.which = n;
    play(at, comes_over_tcp, kept, web::h3{}, web::limits{.connections = 1});
    more = at.reached;
    spared += at.taken && at.closed && !at.told ? 1 : 0;
    gave_way += at.taken && !at.closed && at.told ? 1 : 0;
  }
  CHECK(spared >= 1);
  CHECK(gave_way >= 1);
}

TEST_CASE("web server h3: a block refused at any step costs one connection at most") {
  refuses_each(1);
}

TEST_CASE("web server h3: neither do four in a row, nor all from one step on") {
  refuses_each(4);
  refuses_each(refuse_nth::every_later);
}
