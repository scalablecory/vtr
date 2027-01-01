// http3::server and a streaming handler that flushes: when flush() says true, each byte that the
// response wrote before has been in a datagram that the socket took, whatever holds it up before
// that. What happens while it waits is asked one by one: the client's window, the congestion
// window, a refused datagram, no buffer, a lost datagram, a reset, the connection's end, the
// server's stop, another stream's flush, no memory for the flush.
#include "http3_server_scenario.hpp"

#include <coroutine>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/allocators/testing/refuse_nth.hpp>

using namespace http3_server_scenario;
using refused_frames::refuse_nth;

namespace {

// The server's socket, which counts what it took and refuses what it is told to.
class noted_socket {
public:
  using endpoint_type = socket_t::endpoint_type;
  explicit noted_socket(socket_t below) : below_(std::move(below)) {}

  class receive {
  public:
    receive(noted_socket& of, lease buffer, io::cancel_token token)
        : of_(&of), below_(of.below_.receive_from(std::move(buffer), token)) {}
    bool await_ready() { return below_.await_ready(); }
    bool await_suspend(std::coroutine_handle<> waiter) { return below_.await_suspend(waiter); }
    auto await_resume() {
      auto got = below_.await_resume();
      if (!got.status && of_->keeps != nullptr)
        of_->keeps->push_back(std::move(got.buffer));
      return got;
    }

  private:
    noted_socket* of_;
    decltype(std::declval<socket_t&>().receive_from(std::declval<lease>(),
                                                    std::declval<io::cancel_token>())) below_;
  };
  receive receive_from(lease buffer, io::cancel_token token = {}) {
    return {*this, std::move(buffer), token};
  }
  class send {
  public:
    send(noted_socket& of, lease datagram, endpoint_type to, io::cancel_token token)
        : of_(&of), size_(datagram.size()), refused_(of.refuses != 0), slow_(of.slow != nullptr),
          below_(of.below_.send_to(std::move(datagram), to, token)) { // begun when it is awaited
      if (refused_)
        --of.refuses;
    }
    bool await_ready() { return refused_ || (!slow_ && below_.await_ready()); }
    bool await_suspend(std::coroutine_handle<> waiter) {
      if (!slow_)
        return below_.await_suspend(waiter);
      of_->held = waiter;
      std::exchange(of_->slow, nullptr)->request_cancel();
      return true;
    }
    io::completion<std::size_t> await_resume() {
      if (refused_)
        return {std::unexpected(of_->why), {}};
      io::completion<std::size_t> done{size_, {}};
      if (!slow_) // else it was taken, and lost on the way
        done = below_.await_resume();
      if (done.status) {
        ++of_->datagrams;
        of_->bytes += size_;
      }
      return done;
    }

  private:
    using below = decltype(std::declval<socket_t&>().send_to(
        std::declval<lease>(), std::declval<endpoint_type>(), std::declval<io::cancel_token>()));
    noted_socket* of_;
    std::size_t size_;
    bool refused_, slow_;
    below below_;
  };
  send send_to(lease datagram, endpoint_type to, io::cancel_token token = {}) {
    return {*this, std::move(datagram), to, token};
  }
  auto local_endpoint() const noexcept { return below_.local_endpoint(); }

  std::size_t datagrams = 0, bytes = 0; // that it took
  std::size_t refuses = 0;              // so many of the next ones, with `why`
  io::error why = io::error::no_buffer_space;
  // With it, the next send is under way until the test resumes `held`, and this is requested when
  // it begins.
  io::cancel_source* slow = nullptr;
  std::coroutine_handle<> held{};
  std::vector<lease>* keeps = nullptr; // where the buffer of a canceled receive goes

private:
  socket_t below_;
};

// What a flush said, and what had gone when it did.
struct told {
  std::optional<bool> said;
  time::instant asked, at;
  std::size_t datagrams = 0, bytes = 0; // taken by the socket since the handler's first word
  std::uint64_t turns = 0;              // the driver's, between the question and the answer
  [[nodiscard]] time::duration took() const noexcept { return at - asked; }
};

enum class how : std::uint8_t {
  flush,      // write, then flush()
  level,      // write with io::flush
  behind,     // write, and flush() only when a datagram with it is being sent
  long_after, // write, and flush() a millisecond later
  twice,      // write, flush(), and a second flush(), which is the one that is told
  again,      // write, flush(), write, and a second flush(), which is the one that is told
  head_too,   // write and flush(), the head with them, which has gone before in the others
  no_memory,  // write, and flush() without memory for its frame; then one with it
  last_word,  // at the server's stop, write and flush()
};

// Each request streams `size` bytes, as `way` says, once as many requests run as shall.
struct teller {
  struct for_one {
    explicit for_one(teller& all) noexcept : of(&all) {}
    vtr::task<void> stream(const http::request_head&, auto&, auto& out) {
      teller& all = *of;
      const std::size_t mine = all.running++;
      if (all.running == all.together)
        all.complete.request_cancel();
      if (all.way != how::head_too)
        CHECK(co_await out.flush()); // the head
      co_await io::pause_until(*all.ex, all.ex->now() + time::seconds(60), all.complete.token());
      if (all.way == how::last_word)
        co_await io::pause_until(*all.ex, all.ex->now() + time::seconds(60), out.stop());
      else
        co_await io::pause_until(*all.ex, all.ex->now() + time::seconds(60), all.go.token());
      told& mine_told = all.answers[mine];
      const std::size_t datagrams = all.card->datagrams, bytes = all.card->bytes;
      const std::string text(all.size, 'x');
      io::cancel_source began;
      if (all.way == how::behind)
        all.card->slow = &began;
      if (all.way != how::level)
        CHECK(co_await out.write(std::string_view(text)));
      if (all.way == how::behind) {
        co_await io::pause_until(*all.ex, all.ex->now() + time::seconds(1), began.token());
        CHECK(all.card->held != nullptr);
        CHECK_EQ(all.card->bytes, bytes); // it is under way
      }
      if (all.way == how::long_after)
        co_await io::pause_until(*all.ex, all.ex->now() + time::milliseconds(1), {});
      if (all.way == how::twice || all.way == how::again)
        CHECK(co_await out.flush());
      if (all.way == how::again)
        CHECK(co_await out.write(std::string_view(text)));
      if (all.way == how::no_memory) {
        bool refused = false;
        try {
          const refuse_nth refusal(1);
          auto (std::remove_reference_t<decltype(out)>::* volatile ask)() =
              &std::remove_reference_t<decltype(out)>::flush;
          auto waits = (out.*ask)();
        } catch (const vtr::out_of_space&) {
          refused = true;
        }
        CHECK(refused);
      }
      mine_told.asked = all.ex->now();
      const std::uint64_t turns = all.driver->turns;
      if (all.way == how::level)
        mine_told.said = co_await out.write(std::string_view(text), io::flush);
      else
        mine_told.said = co_await out.flush();
      mine_told.at = all.ex->now();
      mine_told.turns = all.driver->turns - turns;
      mine_told.datagrams = all.card->datagrams - datagrams;
      mine_told.bytes = all.card->bytes - bytes;
      // The handler goes on without a wait until here: what it has not sent would be held up.
      co_await io::pause_until(*all.ex, all.ex->now() + all.stays, {});
    }
    teller* of;
  };

  how way = how::flush;
  std::size_t size = 100;
  std::size_t together = 1;
  time::duration stays{}; // after the flush
  io::cancel_source go{}; // lets them write

  exec::executor* ex = nullptr;
  noted_socket* card = nullptr;
  const quic::driver_stats* driver = nullptr;
  io::cancel_source complete{};
  std::size_t running = 0;
  std::array<told, 2> answers{};
};

using flushed_scenario = scenario<teller, alloc::default_pool, 1, noted_socket>;

// One client with as many requests as `handler.together`, all running and quiet when it returns.
struct quiet {
  explicit quiet(teller& handler, h3::server_config cfg = {})
      : told_by(&handler), sc(handler, {.latency = latency}, 1, cfg) {
    handler.ex = &sc.fx.ex;
    handler.card = &sc.ss;
    handler.driver = &sc.dstats;
    for (std::size_t i = 0; i < handler.together; ++i)
      sc.app.requests.push_back(get("/"));
    sc.app.close_when_done = false;
    sc.fx.ex.spawn(fetch(sc.fx, sc.cs, sc.client, sc.ctls, sc.app, sc.fetched));
    pass(time::seconds(2));
    REQUIRE(handler.running == handler.together);
  }
  // Lets so much time go by.
  void pass(time::duration length) {
    bool over = false;
    sc.fx.ex.spawn(sleep(sc.fx.ex, length, over));
    REQUIRE(sc.fx.run_until([&] { return over; }));
  }
  static vtr::task<void> sleep(exec::executor& ex, time::duration length, bool& over) {
    co_await io::pause_until(ex, ex.now() + length, {});
    over = true;
  }
  // Lets the handlers write, and runs until their flushes have said something.
  bool heard(time::duration within = time::seconds(30)) {
    told_by->go.request_cancel();
    return sc.fx.run_until(
        [&] {
          for (std::size_t i = 0; i < told_by->together; ++i)
            if (!told_by->answers[i].said)
              return false;
          return true;
        },
        within);
  }
  // Until the client has the whole answer.
  bool arrived() {
    return sc.fx.run_until([&] { return sc.app.all_done(); }) &&
           sc.app.requests[0].response_body.size() == told_by->size && !sc.app.requests[0].reset;
  }
  static constexpr time::duration latency = time::milliseconds(5);
  static constexpr time::duration round_trip = latency * 2;
  teller* told_by;
  flushed_scenario sc;
};

} // namespace

TEST_CASE("http3 flush: true says that the socket has taken a datagram with the bytes") {
  for (const how way : {how::flush, how::level}) {
    teller handler{.way = way, .stays = time::seconds(1)};
    quiet at(handler);
    REQUIRE(at.heard());
    const told& got = handler.answers[0];
    CHECK(got.said == true);
    CHECK_EQ(got.datagrams, 1u);
    CHECK(got.bytes > handler.size);
    CHECK_EQ(got.took().ns, 0);
    CHECK(at.arrived());
  }
}

TEST_CASE("http3 flush: bytes in a datagram that the socket hasn't taken yet are not sent") {
  teller handler{.way = how::behind, .stays = time::seconds(1)};
  quiet at(handler);
  CHECK(!at.heard(time::milliseconds(300)));
  REQUIRE(at.sc.ss.held != nullptr);
  at.sc.ss.held.resume();
  REQUIRE(at.heard(time::duration{}));
  CHECK(handler.answers[0].said == true);
  CHECK_EQ(handler.answers[0].datagrams, 1u);
  CHECK(at.arrived());
}

TEST_CASE("http3 flush: when all has gone, a flush says so at once and costs no turn") {
  for (const how way : {how::twice, how::long_after}) {
    teller handler{.way = way, .stays = time::seconds(1)};
    quiet at(handler);
    REQUIRE(at.heard());
    CHECK(handler.answers[0].said == true);
    CHECK_EQ(handler.answers[0].turns, 0u);
    CHECK_EQ(handler.answers[0].datagrams, 1u);
  }
}

TEST_CASE("http3 flush: two streams that flush at once wait for one turn") {
  teller handler{.together = 2, .stays = time::seconds(1)};
  quiet at(handler);
  REQUIRE(at.heard());
  for (const told& got : handler.answers) {
    CHECK(got.said == true);
    CHECK_EQ(got.turns, 1u);
    CHECK_EQ(got.datagrams, 1u); // with both
    CHECK(got.bytes > 2 * handler.size);
  }
}

TEST_CASE("http3 flush: bytes beyond the congestion window wait for the client's word, and the "
          "flush with them") {
  teller handler{.size = 30'000};
  quiet at(handler);
  REQUIRE(at.heard());
  const told& got = handler.answers[0];
  CHECK(got.said == true);
  CHECK(got.bytes > handler.size);
  CHECK(got.took() >= quiet::round_trip);
  CHECK(at.arrived());
}

// With the head in it, QUIC's ring for the stream is as long as the client's first credit: one turn
// sends the whole ring, and the rest waits in the server until the client acknowledges some of it.
TEST_CASE("http3 flush: bytes that wait for room in QUIC are not sent, though QUIC has sent all it "
          "has") {
  teller handler{.way = how::head_too, .size = 20'000};
  quiet at(handler);
  REQUIRE(at.heard());
  const told& got = handler.answers[0];
  CHECK(got.said == true);
  CHECK(got.bytes > handler.size);
  CHECK(got.took() >= quiet::round_trip);
  CHECK(at.arrived());
}

TEST_CASE("http3 flush: a client that reads on lets a flush go on, for longer than one "
          "write_timeout") {
  teller handler{.size = 30'000};
  h3::server_config cfg;
  cfg.write_timeout = time::milliseconds(500);
  quiet at(handler, cfg);
  at.sc.app.read_budget = 0;
  handler.go.request_cancel();
  for (int i = 0; i < 12; ++i) { // half a window each 300 ms: new credit each time
    at.pass(time::milliseconds(300));
    at.sc.app.read_budget += 4'200;
    poke(at.sc);
  }
  REQUIRE(at.heard());
  CHECK(handler.answers[0].said == true);
  CHECK(handler.answers[0].bytes > handler.size);
  CHECK(handler.answers[0].took() > cfg.write_timeout * 2);
  CHECK_EQ(at.sc.stats.write_timeouts, 0u);
}

TEST_CASE("http3 flush: a client that reads nothing has its stream reset after write_timeout, and "
          "the flush says false") {
  teller handler{.size = 20'000}; // more than its window of 8,192
  h3::server_config cfg;
  cfg.write_timeout = time::milliseconds(500);
  quiet at(handler, cfg);
  at.sc.app.read_budget = 0;
  REQUIRE(at.heard());
  CHECK(handler.answers[0].said == false);
  CHECK(handler.answers[0].took() >= cfg.write_timeout);
  CHECK(handler.answers[0].took() < cfg.write_timeout * 2);
  CHECK_EQ(at.sc.stats.write_timeouts, 1u);
  REQUIRE(at.sc.fx.run_until([&] { return at.sc.app.requests[0].done; }));
  CHECK(at.sc.app.requests[0].reset);
}

TEST_CASE("http3 flush: a datagram that the socket refuses is not sent: the flush waits until the "
          "client has the bytes") {
  for (const io::error why : {io::error::no_buffer_space, io::error::connection_refused})
    for (const how way : {how::flush, how::level, how::long_after}) {
      teller handler{.way = way, .stays = time::seconds(1)};
      quiet at(handler);
      at.sc.ss.why = why;
      at.sc.ss.refuses = 1;
      REQUIRE(at.heard());
      const told& got = handler.answers[0];
      CHECK_EQ(at.sc.ss.refuses, 0u);
      CHECK(got.said == true);
      CHECK(got.datagrams >= 1u);
      CHECK(got.bytes > handler.size);
      CHECK(got.took() >= quiet::round_trip);
      CHECK(at.arrived());
    }
}

TEST_CASE("http3 flush: what was refused once doesn't hold up a later flush for good") {
  teller handler{.way = how::again, .stays = time::seconds(1)};
  quiet at(handler);
  at.sc.ss.refuses = 1;
  REQUIRE(at.heard());
  CHECK(handler.answers[0].said == true);
  CHECK_EQ(handler.answers[0].took().ns, 0);
}

TEST_CASE("http3 flush: a datagram that is lost on the way was on the wire") {
  teller handler{.stays = time::seconds(1)};
  quiet at(handler);
  at.sc.fx.net.config().loss = 1;
  REQUIRE(at.heard());
  CHECK(handler.answers[0].said == true);
  CHECK_EQ(handler.answers[0].datagrams, 1u);
  CHECK_EQ(handler.answers[0].took().ns, 0);
  at.sc.fx.net.config().loss = 0;
  CHECK(at.arrived());
}

TEST_CASE("http3 flush: without a buffer for the datagram it waits until there is one") {
  teller handler{.stays = time::seconds(1)};
  quiet at(handler);
  std::vector<lease> taken;
  for (lease one = at.sc.fx.datagrams.try_acquire(); !one.empty();
       one = at.sc.fx.datagrams.try_acquire())
    taken.push_back(std::move(one));
  at.sc.ss.keeps = &taken;
  const std::size_t before = taken.size();
  CHECK(!at.heard(time::milliseconds(300)));
  CHECK(taken.size() > before); // the driver's own, too
  CHECK(at.sc.dstats.no_buffer != 0u);
  at.sc.ss.keeps = nullptr;
  taken.clear();
  REQUIRE(at.heard(time::milliseconds(20)));
  CHECK(handler.answers[0].said == true);
  CHECK_EQ(handler.answers[0].datagrams, 1u);
}

TEST_CASE("http3 flush: a client that resets its stream, or goes, ends the wait with false") {
  for (const bool whole : {false, true}) {
    teller handler{.size = 20'000};
    quiet at(handler);
    at.sc.app.read_budget = 0;
    CHECK(!at.heard(time::milliseconds(500)));
    if (whole)
      at.sc.client.close(0);
    else
      (void)at.sc.client.stop_sending(0, h3::code(h3::error_code::request_cancelled));
    poke(at.sc);
    REQUIRE(at.heard(time::milliseconds(100)));
    CHECK(handler.answers[0].said == false);
    CHECK_EQ(at.sc.stats.write_timeouts, 0u);
  }
}

TEST_CASE("http3 flush: a last word after the server's stop goes, and its flush says true") {
  for (const std::size_t size : {std::size_t{100}, std::size_t{20'000}}) {
    teller handler{.way = how::last_word, .size = size};
    quiet at(handler);
    at.sc.stop_server();
    REQUIRE(at.heard());
    CHECK(handler.answers[0].said == true);
    CHECK(handler.answers[0].bytes > size);
    CHECK(at.arrived());
  }
}

TEST_CASE("http3 flush: without memory for its frame it throws, and the response goes on") {
  teller handler{.way = how::no_memory, .stays = time::seconds(1)};
  quiet at(handler);
  REQUIRE(at.heard());
  CHECK(handler.answers[0].said == true);
  CHECK(handler.answers[0].bytes > handler.size);
  CHECK(at.arrived());
}
