// web::serve with web::h3 when the default pool refuses blocks at any step of a connection of
// HTTP/3, from its first datagram on: at most that connection is lost, no handler outlives it, and
// the next client is answered.
#include "http3_caller.hpp"

#include <new>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/allocators/testing/refuse_nth.hpp>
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

} // namespace

TEST_CASE("web server h3: a block refused at any step costs one connection at most") {
  refuses_each(1);
}

TEST_CASE("web server h3: neither do four in a row, nor all from one step on") {
  refuses_each(4);
  refuses_each(refuse_nth::every_later);
}
