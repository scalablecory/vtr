// An answer that is ready, with the next request already here (decisions 0052 and 0293, item 12):
// it shares a send with the next answer when that one is ready at once, and goes alone as soon as
// the next request's handler waits. Over simulated streams with a virtual clock; the awaited, the
// pulling and the mixed kind of handler.
#include "http_fixture.hpp"
#include <stdexcept>
#include <string>
#include <vtr/testing/testing.hpp>

namespace {

// Answers "<path> done". /long is 3,000 bytes longer; /wait waits a second and /soon a millisecond;
// /react waits until `heard` says that the client has read something, a minute at most; /throws
// waits a millisecond and throws; /stopped waits a minute or for its stop. Under /s/, a mixed
// handler streams the same.
struct waits {
  exec::executor* ex = nullptr;
  int calls = 0;
  bool heard = false;   // set by the client
  bool gave_up = false; // /react's minute passed
  bool stopped = false; // /stopped was asked to stop

  task<void> work(std::string_view path, io::cancel_token stop) {
    ++calls;
    if (path.ends_with("/wait"))
      (void)co_await ex->sleep_for(seconds(1));
    if (path.ends_with("/soon") || path.ends_with("/throws"))
      (void)co_await ex->sleep_for(milliseconds(1));
    if (path.ends_with("/react")) {
      const instant end = ex->now() + seconds(60);
      while (!heard && ex->now() < end)
        (void)co_await ex->sleep_for(milliseconds(1));
      gave_up = !heard;
    }
    if (path.ends_with("/stopped"))
      stopped = !(co_await ex->sleep_for(seconds(60), stop)).has_value();
    if (path.ends_with("/throws"))
      throw std::runtime_error("after a wait");
  }
  task<void> operator()(const http::request& rq, http::response& rs) {
    (void)rs.write(rq.path());
    if (rq.path() == "/long")
      (void)rs.write(std::string(3000, '-'));
    co_await work(rq.path(), rq.stop());
    (void)rs.write(" done");
  }
};
struct pulls : waits {
  static constexpr bool pulls_body = true;
};
struct mixes : waits {
  bool streams(const http::request_head& head) const noexcept {
    return head.target.starts_with("/s/");
  }
  task<void> stream(const http::request_head& head, auto&, auto& out) {
    const std::string path(head.target);
    co_await work(path, out.stop());
    (void)co_await out.write(path + " done");
  }
};

std::string get(std::string_view path) {
  return "GET " + std::string(path) + " HTTP/1.1\r\nHost: a\r\n\r\n";
}

// A connection, its raw client, and what the client read by when.
template <class Handler>
struct held_twin : fixture_t<Handler> {
  sim::legacy::stream_config wire;
  std::string got;
  instant asked{}, first{}, ended{};
  sim::stream_mode_counts writes; // the server's, when the client has read all

  bool broken = false; // the connection ended for want of a frame

  held_twin() { this->h.ex = &this->ex; }

  static task<void> serves(held_twin* f, sim::legacy::stream server) {
    try {
      if (f->frames != nullptr)
        co_await http::serve_connection(std::move(server), f->ex, f->conn_pool, f->resp_pool, f->h,
                                        f->cfg, f->stats, f->stop.token(), *f->frames);
      else
        co_await http::serve_connection(std::move(server), f->ex, f->conn_pool, f->resp_pool, f->h,
                                        f->cfg, f->stats, f->stop.token());
    } catch (const vtr::out_of_space&) {
      f->broken = true;
    }
  }

  // Sends `text`, waits for `pause`, and reads until the connection ends or nothing has come for
  // two minutes.
  task<void> talk(std::string text, duration pause) {
    auto [client, server] = sim::legacy::make_stream_pair(this->b, wire);
    this->ex.spawn(serves(this, std::move(server)));
    asked = this->ex.now();
    co_await send_text(client, this->client_pool.try_acquire(), text);
    if (pause.ns != 0)
      (void)co_await this->ex.sleep_for(pause);
    for (;;) {
      io::cancel_source late;
      exec::executor::deadline limit(this->ex, late, this->ex.now() + seconds(120));
      auto piece = co_await client.read(this->client_pool.try_acquire(), late.token());
      if (!piece.status || *piece.status == 0)
        break;
      if (got.empty())
        first = this->ex.now();
      got.append(reinterpret_cast<const char*>(piece.buffer.bytes().data()), piece.buffer.size());
      ended = this->ex.now();
      this->h.heard = true;
    }
    writes = client.peer_write_modes();
  }
  void ask(const std::string& text, duration pause = {}) { REQUIRE(this->run(talk(text, pause))); }
  // Whether `path` was answered, behind what comes before it in `got`.
  std::size_t at(std::string_view path) const { return got.find(std::string(path) + " done"); }
};

// An answer that is ready, and a handler behind it at `path` that waits for a second.
template <class Handler>
void goes_at_once(const char* path) {
  held_twin<Handler> f;
  f.ask(get("/now") + get(path));
  CHECK_EQ(f.stats.batched, 1u); // it was held
  CHECK(f.first - f.asked < milliseconds(1));
  CHECK(f.ended - f.asked >= seconds(1));
  CHECK(f.at("/now") < f.at(path));
  CHECK_EQ(count(f.got, "HTTP/1.1 200 OK\r\n"), 2u);
}

// A handler at `path` that waits for the client to read the answer before its own.
template <class Handler>
void hears_of_it(const char* path) {
  held_twin<Handler> f;
  f.ask(get("/now") + get(path));
  CHECK(!f.h.gave_up);
  CHECK(f.ended - f.asked < milliseconds(10));
  CHECK(f.at("/now") < f.at(path));
}

// The held answer can't go: the client reads nothing for longer than a write may take.
template <class Handler>
void is_cut(const char* path, int calls) {
  held_twin<Handler> f;
  f.wire.capacity = 500;
  f.cfg.write_timeout = seconds(1);
  f.ask(get("/long") + get(path) + get("/after"), seconds(10));
  CHECK_EQ(count(f.got, "HTTP/1.1 "), 1u);
  CHECK(f.got.find("done") == std::string::npos);
  CHECK_EQ(f.h.calls, calls);
  CHECK_EQ(f.h.stopped, calls == 2);
  CHECK_EQ(f.resp_pool.in_use(), 0u);
}

} // namespace

TEST_CASE("http held: a ready answer goes when the next request's handler waits") {
  goes_at_once<waits>("/wait");
  goes_at_once<pulls>("/wait");
  goes_at_once<mixes>("/wait");
  goes_at_once<mixes>("/s/wait");
}

TEST_CASE("http held: a handler may wait for what the client does with the answer before it") {
  hears_of_it<waits>("/react");
  hears_of_it<pulls>("/react");
  hears_of_it<mixes>("/react");
  hears_of_it<mixes>("/s/react");
}

TEST_CASE("http held: the answers of handlers that never wait share one send") {
  held_twin<waits> f;
  f.ask(get("/a") + get("/b") + get("/c"));
  CHECK_EQ(f.stats.batched, 2u);
  CHECK_EQ(f.writes.write, 1u);
  CHECK_EQ(f.writes.more + f.writes.flush, 0u);
  CHECK(f.at("/a") < f.at("/b"));
  CHECK(f.at("/b") < f.at("/c"));
  CHECK(f.at("/c") != std::string::npos);
}

TEST_CASE("http held: a handler that ends while the held answer is on its way is answered behind "
          "it") {
  held_twin<waits> f;
  f.wire.capacity = 500;
  f.ask(get("/long") + get("/soon") + get("/wait") + get("/now"), milliseconds(100));
  CHECK_EQ(count(f.got, "HTTP/1.1 200 OK\r\n"), 4u);
  CHECK(f.got.find(std::string(3000, '-') + " doneHTTP/1.1 200 OK\r\n") != std::string::npos);
  CHECK(f.at("/soon") < f.at("/wait"));
  CHECK(f.at("/wait") < f.at("/now"));
  CHECK(f.at("/now") != std::string::npos);
}

TEST_CASE("http held: a handler that throws after its wait has its 500 behind the held answer") {
  held_twin<waits> f;
  f.ask(get("/now") + get("/throws") + get("/last"));
  CHECK(f.at("/now") < f.got.find("HTTP/1.1 500 "));
  CHECK(f.got.find("HTTP/1.1 500 ") < f.at("/last"));
  CHECK(f.at("/last") != std::string::npos);
  CHECK_EQ(f.stats.handler_failures, 1u);
}

TEST_CASE("http held: when the held answer can't be sent, the handler is told to stop and nothing "
          "follows") {
  is_cut<waits>("/stopped", 2);
  is_cut<pulls>("/stopped", 2);
  is_cut<mixes>("/s/stopped", 1); // its handler would come after the held answer
}

TEST_CASE("http held: with any one frame refused, a held answer is lost only with its connection") {
  int broken = 0, served = 0;
  for (std::size_t n = 0;; ++n) {
    REQUIRE(n < 60);
    frame_set frames;
    std::size_t refused = 0;
    {
      held_twin<waits> f;
      f.frames = &frames;
      frames.refuse_after = n;
      frames.refusals = 1;
      f.ask(get("/now") + get("/soon"));
      refused = frames.refused;
      if (f.broken || f.got.empty()) { // no frame for a request, or within a send
        ++broken;
        CHECK_EQ(refused, 1u);
      } else {
        // Both are answered, a handler that got no frame with 500.
        ++served;
        CHECK_EQ(count(f.got, "HTTP/1.1 "), 2u);
        CHECK(count(f.got, " done") + count(f.got, "HTTP/1.1 500 ") == 2u);
        if (f.at("/now") != std::string::npos)
          CHECK(f.at("/now") < f.got.rfind("HTTP/1.1 "));
      }
      CHECK_EQ(f.resp_pool.in_use(), 0u);
    }
    CHECK_EQ(frames.in_use(), 0u);
    if (refused == 0)
      break; // it asks for no more than that: every one had its turn
  }
  // Served: a refused frame of either request's watch, of the second handler's own task, and of
  // the held answer's send, without which that answer leaves with the next one; and none.
  if constexpr (vtr::testing::elides_awaited_frames) {
    CHECK(served >= 5);
  } else { // the held answer's send is two frames, and a connection's own can be refused
    CHECK(served >= 6);
    CHECK(broken > 0);
  }
}
