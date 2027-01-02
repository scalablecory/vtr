// http3::server and a streaming handler that flushes: when flush() says true, each byte that the
// response wrote before has been in a datagram that the socket took, whatever holds it up before
// that. What happens while it waits is asked one by one: the client's window, the congestion
// window, a refused datagram, a lost datagram, a reset, the connection's end, the
// server's stop, another stream's flush.
#include "http3_server_scenario.hpp"

#include <coroutine>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/quic/larger_datagrams.hpp>

using namespace http3_server_scenario;

namespace {

// The server's socket, which counts what it took and refuses what it is told to.
class noted_socket {
public:
  using endpoint_type = socket_t::endpoint_type;
  static constexpr bool sends_together = several_sends;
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
        : of_(&of), size_(datagram.size()),
          refused_(of.refuses != 0 && (of.but == 0 || --of.but != 0)),
          too_long_(size_ > of.link_takes), slow_(of.slow != nullptr),
          below_(of.below_.send_to(std::move(datagram), to, token)) { // begun when it is awaited
      if (refused_)
        --of.refuses;
      of.too_long += too_long_ ? 1 : 0;
      refused_ |= too_long_;
    }
    bool await_ready() {
      return refused_ || (!slow_ && of_->pauses == nullptr && below_.await_ready());
    }
    bool await_suspend(std::coroutine_handle<> waiter) {
      if (of_->pauses != nullptr) {
        if (!below_.await_ready() && below_.await_suspend(waiter))
          return true;
        pause_.emplace(of_->pauses);
        pause_->await_suspend(waiter);
        return true;
      }
      if (!slow_)
        return below_.await_suspend(waiter);
      of_->held = waiter;
      std::exchange(of_->slow, nullptr)->request_cancel();
      return true;
    }
    io::completion<std::size_t> await_resume() {
      if (too_long_ && of_->throws)
        io::raise_failure(io::error::message_too_long);
      if (refused_)
        return {std::unexpected(too_long_ ? io::error::message_too_long : of_->why), {}};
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
    bool refused_, too_long_, slow_;
    below below_;
    std::optional<exec::executor::yield_awaiter> pause_;
  };
  send send_to(lease datagram, endpoint_type to, io::cancel_token token = {}) {
    return {*this, std::move(datagram), to, token};
  }
  auto local_endpoint() const noexcept { return below_.local_endpoint(); }
  [[nodiscard]] bool room_to_send() const noexcept { return room; }
  bool never_fragment() noexcept { return true; } // the simulator's network cuts nothing

  bool room = true;                     // on the network card, as it says before a datagram is made
  std::size_t datagrams = 0, bytes = 0; // that it took
  std::size_t refuses = 0;              // so many of the next ones, with `why`
  std::size_t but = 0;                  // of those the one that it takes, counted from 1
  io::error why = io::error::no_buffer_space;
  std::size_t link_takes = 65'535; // refuses each one that is larger, as a value or `throws`
  bool throws = false;
  std::size_t too_long = 0;         // how many were
  exec::executor* pauses = nullptr; // with it, each send ends in a later round of the ready tasks
  // With it, the next send is under way until the test resumes `held`, and this is requested when
  // it begins.
  io::cancel_source* slow = nullptr;
  std::coroutine_handle<> held{};
  std::vector<lease>* keeps = nullptr; // where the buffer of a canceled receive goes

private:
  socket_t below_;
};

constexpr quic::stream_id encoder_stream = 7; // the server's second one

// What a flush said, and what had gone when it did.
struct told {
  std::optional<bool> said;
  time::instant asked, at;
  std::size_t datagrams = 0, bytes = 0; // taken by the socket since the handler's first word
  std::uint64_t turns = 0;              // the driver's, between the question and the answer
  // Octets of QPACK's encoder stream: with this one's head, and those that had not gone.
  std::uint64_t inserts = 0, inserts_left = 0;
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
  last_word,  // at the server's stop, write and flush()
  no_frame,   // write and flush(), and a second one while a datagram without STREAM frames is sent
  // write, flush(), and when the client has it, finish(), whose datagram is refused, and the
  // flush() that is told
  the_end,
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
      const std::string value = std::to_string(mine) + std::string(all.field, '~');
      if (all.field != 0)
        CHECK(out.add_field("x-long", value));
      if (all.three_fields) {
        CHECK(out.add_field("x-long-too", value));
        CHECK(out.add_field("x-long-again", value));
      }
      if (all.way != how::head_too)
        CHECK(co_await out.flush()); // the head
      if (const std::string page(all.before, 'x'); !page.empty())
        CHECK(co_await out.write(std::string_view(page), io::flush));
      co_await io::pause_until(*all.ex, all.ex->now() + time::seconds(60), all.complete.token());
      if (all.way == how::last_word)
        co_await io::pause_until(*all.ex, all.ex->now() + time::seconds(60), out.stop());
      else
        co_await io::pause_until(*all.ex, all.ex->now() + time::seconds(60), all.go.token());
      for (; all.busy && mine == 1 && !all.answers[0].said; ++all.chatted) {
        CHECK(co_await out.write(std::string_view("x"), io::write));
        co_await all.ex->yield();
      }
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
      if (all.way == how::twice || all.way == how::again || all.way == how::the_end)
        CHECK(co_await out.flush());
      if (all.way == how::no_frame) {
        CHECK(co_await out.flush());
        co_await io::pause_until(*all.ex, all.ex->now() + time::milliseconds(200), {});
        all.card->slow = &began;
        co_await io::pause_until(*all.ex, all.ex->now() + time::seconds(1), began.token());
      }
      if (all.way == how::the_end) {
        co_await io::pause_until(*all.ex, all.ex->now() + time::milliseconds(200), {});
        CHECK_EQ(all.ours->unacknowledged(0), 0u);
        CHECK(co_await out.finish());
        all.card->refuses = 1;
      }
      if (all.way == how::again)
        CHECK(co_await out.write(std::string_view(text)));
      mine_told.asked = all.ex->now();
      mine_told.inserts = all.ours->unacknowledged(encoder_stream);
      const std::uint64_t turns = all.driver->turns;
      if (all.way == how::level)
        mine_told.said = co_await out.write(std::string_view(text), io::flush);
      else
        mine_told.said = co_await out.flush();
      mine_told.at = all.ex->now();
      mine_told.turns = all.driver->turns - turns;
      mine_told.inserts_left = all.ours->unsent(encoder_stream);
      mine_told.datagrams = all.card->datagrams - datagrams;
      mine_told.bytes = all.card->bytes - bytes;
      // The handler goes on without a wait until here: what it has not sent would be held up.
      co_await io::pause_until(*all.ex, all.ex->now() + all.stays, {});
    }
    teller* of;
  };

  how way = how::flush;
  std::size_t size = 100;
  std::size_t before = 0; // written and flushed when it runs, seconds before the others
  std::size_t together = 1;
  time::duration stays{}; // after the flush
  io::cancel_source go{}; // lets them write
  // The second one writes a byte whenever it runs, which waits for no other (io::write), until the
  // first has its answer.
  bool busy = false;
  std::size_t chatted = 0;
  std::size_t field = 0; // the length of a field of its own in each head
  bool three_fields = false;

  exec::executor* ex = nullptr;
  const quic::connection* ours = nullptr;
  noted_socket* card = nullptr;
  const quic::driver_stats* driver = nullptr;
  io::cancel_source complete{};
  std::size_t running = 0;
  std::array<told, 6> answers{};
};

// A connection's memory, with a search for larger datagrams, which begins after 16 full ones.
struct searching : storage {
  quic::larger_datagrams larger;
  quic::connection_memory memory() noexcept {
    quic::connection_memory all = storage::memory();
    all.larger = &larger;
    return all;
  }
};
using flushed_scenario = scenario<teller, alloc::default_pool, 1, noted_socket, storage, searching>;

// One client with as many requests as `handler.together`, all running and quiet when it returns.
struct quiet {
  explicit quiet(teller& handler, h3::server_config cfg = {}, h3::settings offers = {},
                 std::size_t link_takes = 65'535, bool throws = false)
      : told_by(&handler), sc(handler, {.latency = latency}, 1, cfg) {
    sc.ss.link_takes = link_takes;
    sc.ss.throws = throws;
    sc.fx.accepts = handler.before != 0 ? 1'500 : 0;
    handler.ours = &sc.srv->conn[0];
    sc.app.offers = offers;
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
           sc.app.requests[0].response_body.size() == told_by->before + told_by->size &&
           !sc.app.requests[0].reset;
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

TEST_CASE(
    "http3 flush: begun while a datagram with nothing of a response is sent, it waits for that "
    "one and no longer") {
  teller handler{.way = how::no_frame, .stays = time::seconds(1)};
  quiet at(handler);
  CHECK(!at.heard(time::milliseconds(300)));
  poke(at.sc);
  CHECK(!at.heard(time::milliseconds(20)));
  REQUIRE(at.sc.ss.held != nullptr);
  at.sc.ss.held.resume();
  REQUIRE(at.heard(time::milliseconds(1)));
  CHECK(handler.answers[0].said == true);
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
  for (const told& got : {handler.answers[0], handler.answers[1]}) {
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
      CHECK(got.took() < time::seconds(2)); // the acknowledgment woke it, not its time-out
      CHECK(at.arrived());
    }
}

TEST_CASE(
    "http3 flush: a probe of the path that the link refuses had nothing of a response, and no "
    "flush waits for it") {
  for (const bool throws : {false, true}) {
    teller handler{.before = 20'000, .stays = time::seconds(1)};
    quiet at(handler, {}, {}, 1'400, throws);
    const std::size_t before = at.sc.ss.too_long;
    REQUIRE(at.heard());
    CHECK_EQ(at.sc.ss.too_long, before + 1); // in this flush's turn
    const told& got = handler.answers[0];
    CHECK(got.said == true);
    CHECK_EQ(got.datagrams, 1u);
    CHECK_EQ(got.took().ns, 0);
    CHECK(at.arrived());
  }
}

TEST_CASE("http3 flush: a larger datagram of a response that the link takes no more is not sent: "
          "the flush waits until the client has the bytes") {
  for (const bool throws : {false, true}) {
    teller handler{.size = 3'000, .before = 60'000, .stays = time::seconds(1)};
    quiet at(handler);
    REQUIRE(at.sc.srv->st[0].larger.probes() == 1u);
    at.sc.ss.link_takes = 1'400;
    at.sc.ss.throws = throws;
    REQUIRE(at.heard());
    CHECK(at.sc.ss.too_long >= 2u);
    const told& got = handler.answers[0];
    CHECK(got.said == true);
    CHECK(got.took() >= quiet::round_trip);
    CHECK(at.arrived());
  }
}

TEST_CASE("http3 flush: when the refused datagram had nothing but the response's end, the flush "
          "waits until the client has that") {
  teller handler{.way = how::the_end, .stays = time::seconds(1)};
  quiet at(handler);
  REQUIRE(at.heard());
  const told& got = handler.answers[0];
  CHECK_EQ(at.sc.ss.refuses, 0u);
  CHECK(got.said == true);
  CHECK(got.took() >= quiet::round_trip);
  CHECK(at.arrived());
}

TEST_CASE("http3 flush: when the refused datagram had nothing but the head's QPACK inserts, the "
          "flush waits until the client has those") {
  teller handler{.way = how::head_too,
                 .stays = time::seconds(1),
                 .field = 900, // all three are more than two packets
                 .three_fields = true};
  quiet at(handler, {}, {.qpack_max_table_capacity = 4096, .qpack_blocked_streams = 16});
  at.sc.ss.refuses = 1000;
  at.sc.ss.but = 2; // the first is full of inserts, and the second has the response too
  CHECK(!at.heard(time::milliseconds(50)));
  CHECK_EQ(at.sc.ss.but, 0u);
  CHECK_EQ(handler.ours->unacknowledged(0), 0u);
  CHECK(handler.ours->unacknowledged(encoder_stream) > 200u);
  CHECK_EQ(handler.ours->unsent(encoder_stream), 0u);
  at.sc.ss.refuses = 0;
  REQUIRE(at.heard());
  CHECK(handler.answers[0].said == true);
  CHECK(handler.answers[0].inserts > 2600u);
  CHECK_EQ(handler.ours->unacknowledged(encoder_stream), 0u);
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

TEST_CASE(
    "http3 flush: without room on the card it waits until there is some, and nothing counts as "
    "sent before") {
  teller handler{.stays = time::seconds(1)};
  quiet at(handler);
  at.sc.ss.room = false;
  const std::size_t before = at.sc.ss.datagrams;
  CHECK(!at.heard(time::milliseconds(300)));
  CHECK_EQ(at.sc.ss.datagrams, before);
  CHECK(handler.ours->unsent(0) > handler.size);
  at.sc.ss.room = true;
  REQUIRE(at.heard(time::milliseconds(20)));
  CHECK(handler.answers[0].said == true);
  CHECK_EQ(handler.answers[0].datagrams, 1u);
  CHECK(at.arrived());
}

TEST_CASE("http3 flush: on a card that never has room it says false after write_timeout") {
  teller handler{};
  h3::server_config cfg;
  cfg.write_timeout = time::milliseconds(500);
  quiet at(handler, cfg);
  at.sc.ss.room = false;
  REQUIRE(at.heard());
  CHECK(handler.answers[0].said == false);
  CHECK(handler.answers[0].took() >= cfg.write_timeout);
  CHECK(handler.answers[0].took() < cfg.write_timeout * 2);
  CHECK_EQ(at.sc.stats.write_timeouts, 1u);
}

TEST_CASE("http3 flush: a server that is stopped on a card without room ends, and with room again "
          "before that the last word goes") {
  for (const bool comes_back : {true, false}) {
    teller handler{.way = how::last_word};
    h3::server_config cfg;
    cfg.drain_timeout = time::seconds(2);
    cfg.write_timeout = time::seconds(60);
    quiet at(handler, cfg);
    at.sc.ss.room = false;
    const time::instant stopped = at.sc.fx.ex.now();
    at.sc.stop_server();
    at.pass(time::seconds(1));
    CHECK(!at.sc.served);
    at.sc.ss.room = comes_back;
    REQUIRE(at.sc.fx.run_until([&] { return at.sc.served; }, time::seconds(10)));
    CHECK(at.sc.fx.ex.now() - stopped <= cfg.drain_timeout + cfg.last_words);
    CHECK(handler.answers[0].said == comes_back);
    if (comes_back)
      CHECK_EQ(at.sc.app.requests[0].response_body.size(), handler.size);
  }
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

TEST_CASE("http3 flush: true says that the client can read the head, also when it refers to QPACK "
          "inserts that go on another stream") {
  // Six responses are more than the congestion window, and whose bytes are left behind depends on
  // how many packets went before: QUIC's streams begin by turns.
  for (int packets = 0; packets < 32; ++packets) {
    teller handler{
        .way = how::head_too, .size = 2400, .together = 6, .stays = time::seconds(1), .field = 400};
    quiet at(handler, {}, {.qpack_max_table_capacity = 4096, .qpack_blocked_streams = 16});
    for (int i = 0; i < packets; ++i) {
      poke(at.sc);
      at.pass(time::milliseconds(20));
    }
    REQUIRE(at.heard());
    std::uint64_t all = 0; // the last one's: all six wrote before one was answered
    for (const told& got : handler.answers)
      all = std::max(all, got.inserts);
    CHECK(all > 2400u); // six inserts
    for (const told& got : handler.answers) {
      CHECK(got.said == true);
      CHECK(got.inserts != 0u);
      CHECK(all - got.inserts_left >= got.inserts);
    }
  }
}

TEST_CASE("http3 flush: packets that bring nothing for the flushes that wait wake none of them") {
  // Every wait arms a timer, and so does the rest of the connection for each packet: what five
  // flushes arm more than one does is theirs.
  std::array<std::uint64_t, 2> armed{};
  for (const std::size_t i : {0u, 1u}) {
    teller handler{.size = 30'000, .together = i == 0 ? 1u : 5u};
    quiet at(handler);
    at.sc.app.read_budget = 0;
    CHECK(!at.heard(time::seconds(1)));
    const std::uint64_t before = at.sc.fx.ex.stats().timers_armed;
    for (int n = 0; n < 50; ++n) {
      poke(at.sc);
      at.pass(time::milliseconds(40));
    }
    armed[i] = at.sc.fx.ex.stats().timers_armed - before;
    CHECK(!handler.answers[0].said.has_value());
  }
  CHECK(armed[0] >= 50u); // the packets came
  CHECK(armed[1] <= armed[0] + 10u);
}

TEST_CASE("http3 flush: the answer comes with the turn that sent the bytes, however busy the "
          "connection is") {
  teller handler{.together = 2, .stays = time::seconds(1), .busy = true};
  quiet at(handler);
  at.sc.ss.pauses = &at.sc.fx.ex;
  REQUIRE(at.sc.fx.run_until([&] {
    handler.go.request_cancel();
    return handler.answers[0].said.has_value();
  }));
  CHECK(handler.answers[0].said == true);
  // The other one filled the turn, and the next had begun when the flush was resumed. Where no send
  // is waited for alone it runs between two turns only: it wrote once for each of the two.
  if (several_sends)
    CHECK_EQ(handler.chatted, 2u);
  else
    CHECK(handler.chatted > 64u);
  CHECK_EQ(handler.answers[0].turns, 2u);
  CHECK(handler.answers[0].datagrams <= 65u);
}
