// What connections that nobody asks anything give back (web::times::quiet), counted in pages of the
// system, for each way in which a handler is wrapped: none, a password, every core; over http and
// https. And that each is answered when its client asks again.
#include "secure_caller.hpp"
#include <cstddef>
#include <deque>
#include <string>
#include <vtr/allocators/pages.hpp>
#include <vtr/exec/with_scope.hpp>
#include <vtr/net/testing/made_up_cores.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/https.hpp>
#include <vtr/web/password.hpp>
#include <vtr/web/testing/caller.hpp>

using namespace lamp_house;

namespace {

constexpr std::string_view password_file = "house.password";
const web::https safe{.credentials = web::kept_in(key_file)};
constexpr std::size_t many = 40;

// What the connections held while they were busy, and when nobody had asked for a while.
struct counted {
  std::size_t busy = 0, quiet = 0;
  int answers = 0;
  [[nodiscard]] std::size_t bytes_back() const {
    return busy > quiet ? (busy - quiet) * alloc::pages::page_size() : 0;
  }
};
// Under a sanitizer pages come from its allocator, which this can't count.
#if VTR_ALLOC_PAGES_FROM_NEW
constexpr bool counts = false;
std::size_t held() { return 0; }
#else
constexpr bool counts = true;
std::size_t held() { return alloc::system_pages_gauge().held; }
#endif

// `many` connections ask one after the other, then nobody for `pause`, then each again, in another
// order.
template <class Caller>
task<void> ask_and_rest(made_up_network& net, std::string text, time::duration pause,
                        counted* out) {
  std::deque<Caller> all;
  for (std::size_t at = 0; at < many; ++at) {
    (void)co_await all.emplace_back(net).connect();
    (void)co_await all.back().say(text);
    const std::string answer = co_await all.back().hear(2_ms);
    out->answers += has(answer, "\r\n\r\noff");
  }
  out->busy = held();
  (void)co_await net.loop().sleep_for(pause);
  out->quiet = held();
  for (std::size_t at = 0; at < many; ++at) {
    Caller& one = all[(at * 7 + 3) % many];
    (void)co_await one.say(text);
    const std::string answer = co_await one.hear(2_ms);
    out->answers += has(answer, "\r\n\r\noff");
  }
}

struct counting : scene {
  counted seen;
  time::duration pause = 1500_ms;
  std::string text = get("/porch");
};
// A caller whose connect() gives nothing back is one of a secure server.
template <class Caller>
task<void> client_of(counting& on) {
  (void)co_await on.sleep(1_ms);
  co_await ask_and_rest<Caller>(on.net, on.text, on.pause, &on.seen);
  on.stop();
}
// What came back for each connection, of all that were answered twice.
template <class Caller, class... Option>
std::size_t back_from_each(time::duration pause, const Option&... option) {
  counting at;
  at.pause = pause;
  play(at, client_of<Caller>, option...);
  CHECK_EQ(at.seen.answers, int{2 * many});
  return at.seen.bytes_back() / many;
}

} // namespace

TEST_CASE("web server quiet: after a second without a request a connection gives 16 KiB back, and "
          "over https 80") {
  const std::size_t plain = back_from_each<caller>(1500_ms);
  const std::size_t secure = back_from_each<secure_caller>(1500_ms, safe);
  CHECK(!counts || plain >= 15'000);
  CHECK(!counts || secure >= 79'000);
}

TEST_CASE("web server quiet: before times::quiet nothing goes back, and never with zero or more "
          "than times::silence") {
  const auto keeps = [](time::duration pause, const web::times& waits) {
    CHECK(back_from_each<caller>(pause, waits) < 1000);
    CHECK(back_from_each<secure_caller>(pause, safe, waits) < 1000);
  };
  keeps(400_ms, {}); // (the first of them has waited for the others before)
  keeps(4_s, {.quiet = 5_s});
  keeps(20_s, {.quiet = {}});
  keeps(4_s, {.silence = 10_s, .quiet = 11_s});
  CHECK(web::times{.quiet = {}}.valid());
  CHECK(!web::times{.quiet = time::nanoseconds(-1)}.valid());
}

TEST_CASE("web server quiet: also behind a password") {
  counting at;
  const web::password locked{.kept = web::kept_in(password_file)};
  play(
      at,
      [](counting& on) -> task<void> {
        (void)co_await on.sleep(1_ms);
        constexpr std::string_view shows = "the password is ";
        std::string word;
        for (const std::string& line : on.net.told())
          if (const auto place = line.find(shows); place != std::string::npos)
            word = line.substr(place + shows.size(), 14);
        on.text = "GET /porch HTTP/1.1\r\nHost: localhost\r\nAuthorization: " +
                  web::testing::detail::basic_field(word) + "\r\n\r\n";
        co_await ask_and_rest<caller>(on.net, on.text, on.pause, &on.seen);
        on.stop();
      },
      locked);
  CHECK_EQ(at.seen.answers, int{2 * many});
  CHECK(!counts || at.seen.bytes_back() / many >= 15'000);
}

namespace {
std::string_view off() { return "off"; }
struct dark : web::routes<web::get<"/porch", off>> {};
template <class Caller>
task<void> ask_cores(made_up_network& net, counted* seen) {
  co_await ask_and_rest<Caller>(net, get("/porch"), 1500_ms, seen);
  net.press_ctrl_c();
}
// What came back for each connection of a server on two cores.
template <class Caller, class Serves>
std::size_t back_from_cores(Serves serves) {
  made_up_network net;
  counted seen;
  net::testing::made_up_cores on(net, 2);
  net.after(100_ms, [&] { REQUIRE(net.loop().spawn(ask_cores<Caller>(net, &seen))); });
  on.run(serves);
  CHECK_EQ(seen.answers, int{2 * many});
  return seen.bytes_back() / many;
}
} // namespace

TEST_CASE("web server quiet: also on every core") {
  const std::size_t plain =
      back_from_cores<caller>([](auto& own) { return web::serve<dark>(own); });
  const std::size_t secure =
      back_from_cores<secure_caller>([](auto& own) { return web::serve<dark>(own, safe); });
  CHECK(!counts || plain >= 15'000);
  CHECK(!counts || secure >= 79'000);
}
