// What a connection that speaks HTTP/2 holds while nobody asks it anything, counted in pages of the
// system: how much more than one that speaks HTTP/1.1 and keeps its buffer (no times::quiet). The
// clients are the same for both, a few bytes written by hand, so what they hold is no part of it.
#include "http2_by_hand.hpp"
#include "secure_caller.hpp"
#include <cstddef>
#include <cstdio>
#include <deque>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/allocators/pages.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/h2.hpp>
#include <vtr/web/https.hpp>

using namespace lamp_house;

namespace {

const web::https safe{.credentials = web::kept_in(key_file)};
constexpr web::times keeps_its_buffer{.quiet = {}};

// Under a sanitizer pages come from its allocator, which this can't count.
#if VTR_ALLOC_PAGES_FROM_NEW
constexpr bool counts = false;
std::size_t held() { return 0; }
#else
constexpr bool counts = true;
std::size_t held() { return alloc::system_pages_gauge().held * alloc::pages::page_size(); }
#endif

struct resting : scene {
  std::size_t many = 0;  // connections
  int at_once = 0;       // requests of each, all before the first answer; 0: one of HTTP/1.1
  std::size_t each = 0;  // bytes, once nobody asks
  std::size_t right = 0; // connections with all their answers
};

task<void> open(caller& one, bool) { (void)co_await one.connect(); }
task<void> open(secure_caller& one, bool http2) {
  static constexpr std::string_view versions[] = {"h2"};
  co_await one.connect(http2 ? std::span(versions) : std::span<const std::string_view>());
}

// `count` more connections, each of which asks once, one after the other.
template <class Caller>
task<void> ask(resting& on, std::deque<Caller>& all, std::size_t count) {
  for (std::size_t i = 0; i < count; ++i) {
    co_await open(all.emplace_back(on.net), on.at_once != 0);
    std::string text = on.at_once == 0 ? get("/porch") : preface() + settings;
    for (int k = 0; k < on.at_once; ++k)
      text += request("/porch", static_cast<char>(2 * k + 1));
    (void)co_await all.back().say(std::move(text));
    const std::string answer = co_await all.back().hear(2_ms);
    if (on.at_once == 0)
      on.right += has(answer, "\r\n\r\noff");
    else
      on.right += how_many(frames_in(answer), http2::frame_type::data) ==
                  static_cast<std::size_t>(on.at_once);
  }
}
template <class Caller>
task<void> ask_and_rest(resting& on) {
  (void)co_await on.sleep(1_ms);
  std::deque<Caller> all;
  co_await ask(on, all, 8); // what the program holds once, whoever asks
  (void)co_await on.sleep(3_s);
  const std::size_t before = held();
  co_await ask(on, all, on.many);
  (void)co_await on.sleep(3_s);
  const std::size_t after = held();
  on.each = after > before ? (after - before) / on.many : 0;
  on.stop();
}

// The bytes of each connection, whose client sent `at_once` requests together.
template <class Caller, class... Option>
std::size_t held_by_each(std::size_t many, int at_once, const Option&... option) {
  resting at;
  at.many = many;
  at.at_once = at_once;
  play(at, ask_and_rest<Caller>, option..., web::h2{}, keeps_its_buffer);
  CHECK_EQ(at.right, many + 8);
  return at.each;
}
// How much more one of HTTP/2 holds.
template <class Caller, class... Option>
std::size_t more_by_http2(std::size_t many, int at_once, const Option&... option) {
  const std::size_t with = held_by_each<Caller>(many, at_once, option...);
  const std::size_t without = held_by_each<Caller>(many, 0, option...);
  std::printf("%zu connections, %d at once: %zu bytes each, with HTTP/1.1 %zu\n", many, at_once,
              with, without);
  return with > without ? with - without : 0;
}

} // namespace

TEST_CASE("web server h2 rest: a quiet connection of HTTP/2 holds as much as one of HTTP/1.1 and "
          "its state, of a thousand") {
  const std::size_t more = more_by_http2<caller>(1000, 1);
  CHECK(!counts || more >= 1'000); // (it does count)
  CHECK(more <= 135'000);
}

TEST_CASE("web server h2 rest: the same over TLS") {
  CHECK(more_by_http2<secure_caller>(counts ? 1000 : 20, 1, safe) <= 135'000);
}

TEST_CASE("web server h2 rest: also when its client once asked for sixty at once") {
  CHECK(more_by_http2<caller>(200, 60) <= 135'000);
}
