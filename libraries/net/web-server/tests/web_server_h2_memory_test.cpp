// web::serve with web::h2 when the pool refuses a block at any step of a connection of HTTP/2: the
// client gets an answer, a 503, its stream reset or a closed connection, never silence; no
// handler outlives its connection; and the next request is answered. The program can refuse
// each block of the default pool in turn.
#include "http2_by_hand.hpp"
#include "lamp_house.hpp"

#include <array>
#include <new>
#include <optional>
#include <string>
#include <string_view>
#include <vtr/allocators/testing/refuse_nth.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/h2.hpp>

using namespace lamp_house;
using refused_frames::refuse_nth;

namespace {

// More steps than any request here has.
constexpr std::size_t too_many_steps = 200;

// A stream that ends by itself, behind its one event.
task<void> short_news(web::event_writer& out, house&) { (void)co_await out.send({.data = "one"}); }
// A second event comes 200 ms behind the first, for which it asks a block of the pool whatever the
// compiler: the writer calls through a pointer, so the frame is never left out.
task<void> late_news(web::event_writer& out, house& home) {
  (void)co_await out.send({.data = "one"});
  (void)co_await home.loop->sleep_for(200_ms);
  (void)co_await out.send({.data = "two"});
}
struct api
    : web::routes<web::get<"/porch", porch>, web::get<"/think", think>, web::events<"/news", news>,
                  web::events<"/short", short_news>, web::events<"/late", late_news>> {};

// How often each end was seen. `spared`: a stream was reset, and the other one was not.
struct seen {
  int answered = 0, refused = 0, closed = 0, client = 0, spared = 0;
};

struct short_scene : scene {
  std::string request;
  std::size_t which, count;
  bool later; // the blocks are refused while the handler runs already, and /late's beside it
  seen all{};
  bool reached = false; // that many blocks were asked for
  short_scene(std::string what, std::size_t n, std::size_t how_many, bool while_it_runs)
      : request(std::move(what)), which(n), count(how_many), later(while_it_runs) {}
};

task<void> ask(short_scene& on) {
  (void)co_await on.sleep(1_ms);
  {
    caller one(on.net);
    std::optional<refuse_nth> refusal;
    std::string got;
    try {
      const bool taken = co_await one.connect();
      REQUIRE(taken);
      if (on.later) {
        (void)co_await one.say(preface() + settings + on.request + request("/late", 3));
        (void)co_await on.sleep(100_ms);
        refusal.emplace(on.which, on.count);
        (void)co_await one.say(ping);
      } else {
        refusal.emplace(on.which, on.count);
        // The PING is answered while the handler runs.
        (void)co_await one.say(preface() + settings + on.request + ping);
      }
      got = co_await one.hear(5_s);
      on.reached = refusal->refused() != 0;
      refusal.reset();
      bool answered = false, refused = false;
      std::array<bool, 4> reset{}; // by stream
      std::string late;
      for (const heard_frame& frame : frames_in(got)) {
        if (frame.type == http2::frame_type::rst_stream)
          reset[frame.stream & 3] = true;
        if (frame.stream == 3 && frame.type == http2::frame_type::data)
          late += frame.content;
        const bool ok = frame.type == http2::frame_type::headers && frame.content[0] == '\x88';
        answered |= ok;
        refused |= frame.type == http2::frame_type::rst_stream ||
                   (frame.type == http2::frame_type::headers && !ok);
      }
      on.all.answered += answered;
      on.all.refused += refused;
      on.all.closed += one.closed;
      CHECK(answered || refused || one.closed);
      if (on.later && !one.closed) {
        CHECK(reset[3] || late == "data:one\n\ndata:two\n\n");
        if (on.count == 1)
          CHECK(!(reset[1] && reset[3]));
        if (reset[3] && !reset[1] && has(got, on.request == request("/think", 1) ? "thought" : ""))
          ++on.all.spared;
      }
    } catch (const vtr::out_of_space&) { // the client's own part
      ++on.all.client;
    } catch (const std::bad_alloc&) {
      ++on.all.client;
    }
    if (refusal)
      on.reached = refusal->refused() != 0;
  }
  // Behind all that a handler waits for: one that outlived its connection would come back now.
  (void)co_await on.sleep(3_s);
  CHECK_EQ(on.home.thinking, 0);
  const std::string after = co_await answer_to(on.net, get("/porch"));
  CHECK(has(after, "\r\n\r\noff"));
  on.stop();
}

void refuses_each(std::size_t count, bool later) {
  for (const std::string_view path : {"/porch", "/think", "/news", "/short"}) {
    seen all;
    bool more = true;
    std::size_t n = 1;
    for (; more; ++n) {
      REQUIRE(n < too_many_steps);
      short_scene at(request(path, 1), n, count, later);
      play<api>(at, ask, web::h2{});
      more = at.reached;
      all.answered += at.all.answered;
      all.refused += at.all.refused;
      all.closed += at.all.closed;
      all.spared += at.all.spared;
    }
    CHECK(n > 2);
    CHECK(all.answered >= 1);
    // Whether the connection asks for a block itself while a handler runs is the compiler's choice.
    CHECK((later ? all.closed + all.spared : all.closed) >= 1);
    if (later && count == 1)
      CHECK(all.spared >= 1);
    // With one block refused the connection has what it needs to say so.
    if (count == 1 && !later && path != "/porch")
      CHECK(all.refused >= 1);
  }
}

} // namespace

TEST_CASE("web server h2: a block refused at any step costs one connection at most") {
  refuses_each(1, false);
}

TEST_CASE("web server h2: a pool that stays empty from any step on is told at once") {
  refuses_each(refuse_nth::every_later, false);
}

TEST_CASE("web server h2: a block refused while two handlers run costs one of them its stream, or "
          "both their connection") {
  refuses_each(1, true);
  refuses_each(refuse_nth::every_later, true);
}
