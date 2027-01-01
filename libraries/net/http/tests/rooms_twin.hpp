// HTTP/1.1 for http's suite of ends (vtr/http/testing/room_ends.hpp), and for the cases of rooms
// that HTTP/1.1 alone has: a served handler with a client that opens a connection for each
// request, over simulated streams with a virtual clock. The client reads `takes` bytes, and the
// server hears of it `latency` later.
#pragma once

#include "answer_bytes.hpp"
#include "http_fixture.hpp"
#include <algorithm>
#include <cstdint>
#include <list>
#include <optional>
#include <string>
#include <string_view>
#include <vtr/allocators/testing/refuse_nth.hpp>
#include <vtr/http/testing/room_ends.hpp>
#include <vtr/testing/testing.hpp>

namespace {

namespace ends = vtr::http::testing::room_ends;

// An answer with the client's end of its connection.
template <class Client>
struct basic_wire_answer : answer_bytes {
  explicit basic_wire_answer(Client end) noexcept : client(std::move(end)) {}
  Client client;
  io::cancel_source stop_reading;
};
using wire_answer = basic_wire_answer<sim::legacy::stream>;

// What lies below a twin's connections: here simulated streams, and in rooms_below.hpp others.
struct simulated_below {
  using world = simulated_world;
  using client = sim::legacy::stream;
  using server = sim::legacy::stream;
  // How much later than the client's own reading the server may hear of it.
  static constexpr duration settles{};
  // Bytes of a request's body, at most, in the random test.
  static constexpr std::size_t most_body = 40'000;
  std::pair<client, server> pair(auto& f, const sim::stream_config& pipe) {
    return sim::legacy::make_stream_pair(f.b, pipe);
  }
  void end(auto&) {} // the connections are over
};

// A streaming handler as a mixed one, whose client is watched while it runs (mixed_handler).
template <class Site>
struct watched : Site {
  bool streams(const http::request_head&) const noexcept { return true; }
  task<void> operator()(const http::request&, http::response&) { co_return; }
};
template <class Site>
  requires http::mixed_handler<Site>
struct watched<Site> : Site {};

// HTTP/1.1 for the suites. `Watched`: with a watch on the client while a handler runs, without
// which the server hears that it left from a write alone. `Size`: bytes of the response pool's
// buffers. `Times`: how much more the client takes than the suite says, whose few bytes are of a
// body alone, where here they are of the head and the chunks' lines too.
template <std::size_t Size, std::uint32_t Times = 1, bool Watched = false,
          class Below = simulated_below>
struct over_http1_of {
  using timers = exec::executor;
  struct refusal {
    refused_frames::refuse_nth next{1};
  };
  static constexpr std::size_t buffer = Size;

  template <class Site>
  struct twin
      : fixture_t<std::conditional_t<Watched, watched<Site>, Site>, Size, typename Below::world> {
    using base =
        fixture_t<std::conditional_t<Watched, watched<Site>, Site>, Size, typename Below::world>;
    using answer_type = basic_wire_answer<typename Below::client>;
    explicit twin(const ends::options& of)
        : takes(of.takes * Times), latency(of.latency), memory(of.memory) {
      if constexpr (requires { this->h.ex; })
        this->h.ex = &this->ex;
      if constexpr (requires { this->h.pool; })
        this->h.pool = &this->resp_pool;
      pipe.latency = of.latency;
      pipe.capacity = of.transport != 0 ? of.transport : takes == 0 ? 1000 : takes;
      this->cfg.write_timeout = of.write_timeout;
    }
    ~twin() {
      base::stop.request_cancel();
      for (answer_type& each : all) {
        each.stop_reading.request_cancel();
        each.client.close();
      }
      (void)this->run_until([this] { return this->ex.stats().live_tasks == 0; }, seconds(120));
      below.end(*this);
    }
    std::uint32_t takes;
    duration latency;
    alloc::arena_memory* memory; // of every connection's arenas, when not null
    sim::stream_config pipe;
    Below below; // (the answers' streams may refer to it)
    std::list<answer_type> all;

    // Opens a connection and sends `text` on it: one request, or several.
    answer_type& send(std::string text, bool head = false) {
      auto [client, server] = below.pair(*this, pipe);
      answer_type& one = all.emplace_back(std::move(client));
      one.head = head;
      this->ex.spawn(serves(std::move(server)));
      this->ex.spawn(reads(one));
      this->ex.spawn(writes(one, std::move(text)));
      return one;
    }
    // The same client sends more.
    void also(answer_type& one, std::string text) { this->ex.spawn(writes(one, std::move(text))); }
    answer_type& ask(const char* path, const char* method = "GET") {
      return send(std::string(method) + " " + path + " HTTP/1.1\r\nHost: a\r\n\r\n",
                  std::string_view(method) == "HEAD");
    }
    template <class Done>
    bool until(Done&& done, duration limit = seconds(10)) {
      return this->run_until(done, limit);
    }
    void pass(duration time) {
      const instant end = now() + time;
      this->ex.spawn(sleep(this->ex, time));
      (void)until([&] { return now() >= end; }, time + seconds(1));
    }
    instant now() { return this->w.now(); }
    void stop() { base::stop.request_cancel(); }
    void takes_back(answer_type& one) {
      one.stop_reading.request_cancel();
      one.client.close();
      one.ended = true;
    }
    void stops_reading() {
      for (answer_type& each : all)
        each.stop_reading.request_cancel();
    }
    void hangs_up() {
      for (answer_type& each : all)
        each.client.close();
    }
    bool closed() const {
      return std::ranges::any_of(all, [](const answer_type& each) { return each.closed; });
    }
    std::uint32_t held() { return this->resp_pool.in_use(); }
    std::uint32_t connections() { return serving; }
    // One connection's task.
    task<void> serves(typename Below::server server) {
      ++serving;
      alloc::arena_memory own{};
      try {
        co_await http::serve_connection(std::move(server), this->ex, this->conn_pool,
                                        this->resp_pool, this->h, this->cfg, this->stats,
                                        base::stop.token(), vtr::default_frames,
                                        memory != nullptr ? *memory : own);
      } catch (const vtr::out_of_space&) { // a refused frame, which serve() counts
        ++this->stats.frame_refusals;
      }
      --serving;
    }

  private:
    std::uint32_t serving = 0;
    static task<void> sleep(exec::executor& on, duration time) {
      (void)co_await on.sleep_for(time);
    }
    task<void> writes(answer_type& to, std::string text) {
      for (std::size_t at = 0; at < text.size(); at += 4096)
        co_await send_text(to.client, this->client_pool.try_acquire(),
                           std::string_view(text).substr(at, 4096));
    }
    task<void> reads(answer_type& one) {
      if (takes == 0)
        co_return;
      while (!one.stop_reading.token().requested()) {
        auto c =
            co_await one.client.read(this->client_pool.try_acquire(), one.stop_reading.token());
        if (!c.status && c.status.error() == io::error::canceled)
          co_return;
        one.broken = !c.status.has_value();
        one.closed = one.broken || *c.status == 0;
        one.raw.append(reinterpret_cast<const char*>(c.buffer.bytes().data()), c.buffer.size());
        one.look();
        if (one.closed)
          co_return;
        if (takes < 65535)
          (void)co_await this->ex.sleep_for(latency); // the server hears of it then
      }
    }
  };
};
using over_http1 = over_http1_of<65536>;
using over_http1_watched = over_http1_of<65536, 1, true>;

// Writes `text` to the server and has the `nth` frame from there on refused: the client takes none
// behind this, and the server has not looked yet.
template <class Twin>
task<void> arms(Twin& f, typename Twin::answer_type& one, std::string text, std::size_t nth,
                std::optional<refused_frames::refuse_nth>& refusal) {
  lease piece = f.client_pool.try_acquire();
  std::memcpy(piece.append(static_cast<std::uint32_t>(text.size())).data(), text.data(),
              text.size());
  (void)co_await one.client.write(std::move(piece));
  refusal.emplace(nth);
}

// Runs `request` with each of the server's frames refused in its turn, and calls `ended` with what
// the client has at the connection's end, or when `done`. Not for a frame of the connection itself
// (its reads, the coroutine of a request), whose refusal ends it without an answer, whatever its
// handler is: server_stats::frame_refusals counts those, and only an `ended` with a third argument,
// whether it was one, is called for them too. Returns how many were refused.
template <class Site, class Below = simulated_below>
std::size_t each_refused(const std::string& request, auto&& ready, auto&& done, auto&& ended) {
  for (std::size_t nth = 1; nth < 100; ++nth) {
    std::optional<refused_frames::refuse_nth> refusal; // after the twin's end, no frame is refused
    typename over_http1_of<4096, 1, false, Below>::template twin<Site> f(ends::options{});
    ready(f);
    auto& s = f.send("");
    f.pass(milliseconds(1)); // the connection waits for a request
    f.ex.spawn(arms(f, s, request, nth, refusal));
    REQUIRE(f.until([&] { return f.connections() == 0 || done(f, s); }, seconds(30)));
    const bool any = refusal->refused() != 0;
    refusal.reset(); // (the test takes frames too)
    f.pass(milliseconds(1));
    const bool own = f.stats.frame_refusals != 0;
    if constexpr (requires { ended(s, any, own); })
      ended(s, any, own);
    else if (!own)
      ended(s, any);
    f.stop();
    REQUIRE(f.until([&] { return f.connections() == 0; }, seconds(30)));
    CHECK_EQ(f.held(), 0u);
    if (!any)
      return nth - 1;
  }
  return 0;
}

} // namespace
