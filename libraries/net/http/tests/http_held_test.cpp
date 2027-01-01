// An answer that is ready, with the next request already here (decisions 0052 and 0293, item 12):
// it shares a send with the next answer when that one is ready at once, and goes alone as soon as
// the next request's handler waits. Over simulated streams with a virtual clock; every kind of
// handler that holds. The last case draws its pipelines, its clients and its stops at random.
#include "http_fixture.hpp"
#include <functional>
#include <stdexcept>
#include <string>
#include <vector>
#include <vtr/sim/search.hpp>
#include <vtr/testing/testing.hpp>

namespace {

// Answers "<target> done"; what a path does may be followed by "?" and a number. /long is 3,000
// bytes longer; /wait waits a second and /soon a millisecond; /react waits until `heard` says that
// the client has read something, a minute at most or for its stop; /throws waits a millisecond and
// throws; /stopped waits a minute or for its stop; /reads waits a millisecond, then reads its body.
// What begins with /keeps first takes the connection's buffer. Under /s/, a mixed handler streams
// the same; /s/abort gives its response up.
struct waits {
  exec::executor* ex = nullptr;
  int calls = 0;
  std::size_t read = 0; // of /reads' body
  bool heard = false;   // set by the client
  bool gave_up = false; // /react ended unheard
  bool stopped = false; // /stopped was asked to stop
  http::retention_budget keeping{std::uint64_t{1} << 20};
  http::retained kept; // the last buffer that a /keeps took

  task<void> work(std::string_view path, io::cancel_token stop) {
    ++calls;
    if (path.ends_with("/wait"))
      (void)co_await ex->sleep_for(seconds(1));
    if (path.ends_with("/soon") || path.ends_with("/throws") || path.ends_with("/reads"))
      (void)co_await ex->sleep_for(milliseconds(1));
    if (path.ends_with("/react")) {
      const instant end = ex->now() + seconds(60);
      while (!heard && ex->now() < end && !stop.requested())
        (void)co_await ex->sleep_for(milliseconds(1));
      gave_up |= !heard;
    }
    if (path.ends_with("/stopped"))
      stopped = !(co_await ex->sleep_for(seconds(60), stop)).has_value();
    if (path.ends_with("/throws"))
      throw std::runtime_error("after a wait");
  }
  task<void> operator()(const http::request& rq, http::response& rs) {
    (void)rs.write(rq.target());
    if (rq.path() == "/long")
      (void)rs.write(std::string(3000, '-'));
    if (rq.path().starts_with("/keeps"))
      kept = rq.detach(keeping);
    co_await work(rq.path(), rq.stop());
    if (rq.path() == "/reads") {
      read += rq.body.size();
      for (bool more = rq.streamed_body() != nullptr; more;) {
        const auto piece = co_await rq.streamed_body()->read();
        more = piece && !piece->empty();
        read += more ? piece->size() : 0;
      }
    }
    (void)rs.write(" done");
  }
};
struct pulls : waits {
  static constexpr bool pulls_body = true;
};
// Waits a millisecond, and writes nothing when it is stopped meanwhile.
struct obeys : waits {
  task<void> operator()(const http::request& rq, http::response& rs) {
    ++calls;
    const auto slept = co_await ex->sleep_for(milliseconds(1), rq.stop());
    if (!slept)
      co_return;
    (void)rs.write(rq.target());
    (void)rs.write(" done");
  }
};
// Gives the server an awaiter of its own around `Base`'s task, as a router does.
template <class Base>
struct lent : Base {
  struct answer {
    task<void> work;
    bool await_ready() const noexcept { return false; }
    std::coroutine_handle<> await_suspend(std::coroutine_handle<> caller) noexcept {
      return task<void>::awaiter{work.handle()}.await_suspend(caller);
    }
    void await_resume() { task<void>::awaiter{work.handle()}.await_resume(); }
  };
  answer operator()(const http::request& rq, http::response& rs) {
    task<void> own = Base::operator()(rq, rs);
    return {std::move(own)};
  }
};
using lends = lent<waits>;
// Never waits: the buffered kind.
struct plain : waits {
  void operator()(const http::request& rq, http::response& rs) {
    ++calls;
    (void)rs.write(rq.path());
    (void)rs.write(" done");
  }
};
struct mixes : waits {
  bool streams(const http::request_head& head) const noexcept {
    return head.target.starts_with("/s/");
  }
  task<void> stream(const http::request_head& head, auto&, auto& out) {
    const std::string target(head.target);
    if (target == "/s/abort") {
      out.abort();
      co_return;
    }
    co_await work(std::string_view(target).substr(0, target.find('?')), out.stop());
    (void)co_await out.write(target + " done");
  }
};

std::string get(std::string_view path) {
  return "GET " + std::string(path) + " HTTP/1.1\r\nHost: a\r\n\r\n";
}
// The same with a head longer than any other here.
std::string long_get(std::string_view path) {
  return "GET " + std::string(path) + " HTTP/1.1\r\nHost: a\r\nX-Pad: " + std::string(200, 'p') +
         "\r\n\r\n";
}
std::string post(std::string_view path, std::size_t size) {
  return "POST " + std::string(path) +
         " HTTP/1.1\r\nHost: a\r\nContent-Length: " + std::to_string(size) + "\r\n\r\n" +
         std::string(size, 'b');
}

// A connection, its raw client, and what the client read by when.
template <class Handler>
struct held_twin : fixture_t<Handler> {
  sim::legacy::stream_config wire;
  std::string got;
  instant asked{}, first{}, ended{};
  sim::stream_mode_counts writes; // the server's, when the client has read all

  bool broken = false;   // the connection ended for want of a frame
  duration stop_after{}; // the server stops then; never when 0

  held_twin() { this->h.ex = &this->ex; }

  static task<void> stops(held_twin* f) {
    (void)co_await f->ex.sleep_for(f->stop_after);
    f->stop.request_cancel();
  }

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
    if (stop_after.ns != 0)
      this->ex.spawn(stops(this));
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

// The held answer can't go: the client reads nothing for longer than a write may take, or than
// the server runs (`stop_after`). `next` is the request behind it.
template <class Handler>
void is_cut(const std::string& next, int calls, duration stop_after = {}) {
  held_twin<Handler> f;
  f.wire.capacity = 500;
  f.stop_after = stop_after;
  f.cfg.write_timeout = seconds(stop_after.ns != 0 ? 9 : 1);
  f.ask(get("/long") + next + get("/after"), seconds(10));
  CHECK_EQ(count(f.got, "HTTP/1.1 "), 1u);
  CHECK(f.got.find("done") == std::string::npos);
  CHECK_EQ(f.h.calls, calls);
  CHECK_EQ(f.h.stopped, calls == 2);
  CHECK_EQ(f.h.keeping.detached > 0, next.find("/keeps") != std::string::npos);
  CHECK_EQ(f.resp_pool.in_use(), 0u);
}

// A handler that took the connection's buffer, when the held answer before its own can't go. The
// bytes behind its request, which are all that the new buffer holds, are fewer than its own.
template <class Handler>
void is_cut_without_its_buffer() {
  const std::string next = long_get("/keeps/stopped");
  REQUIRE(next.size() > get("/after").size());
  is_cut<Handler>(next, 2);
  is_cut<Handler>(next, 2, milliseconds(500));
}

// Two requests when the pool has one response buffer left.
template <class Handler>
void shares_the_last_buffer(const char* path) {
  held_twin<Handler> f;
  std::vector<lease> taken;
  for (lease l = f.resp_pool.try_acquire(); !l.empty(); l = f.resp_pool.try_acquire())
    taken.push_back(std::move(l));
  REQUIRE(!taken.empty());
  taken.pop_back();
  f.ask(get("/now") + get(path));
  CHECK_EQ(count(f.got, "HTTP/1.1 200 OK\r\n"), 2u);
  CHECK(f.at("/now") < f.at(path));
  CHECK_EQ(f.stats.batched, 0u);
}

// "/now" and then `path`, over and over, each time with another one of the connection's frames
// refused, until none was: `judge(twin)` for each run.
template <class Handler, class Judge>
void with_each_frame_refused(const char* path, Judge judge) {
  for (std::size_t n = 0;; ++n) {
    REQUIRE(n < 60);
    frame_set frames;
    std::size_t refused = 0;
    {
      held_twin<Handler> f;
      f.frames = &frames;
      frames.refuse_after = n;
      frames.refusals = 1;
      f.ask(get("/now") + get(path));
      refused = frames.refused;
      CHECK(!f.broken || refused == 1);
      judge(f);
      CHECK_EQ(f.resp_pool.in_use(), 0u);
    }
    CHECK_EQ(frames.in_use(), 0u);
    if (refused == 0)
      break; // it asks for no more than that: every one had its turn
  }
}

// How "/now" and "/soon" end with each frame refused.
struct ends {
  int broken = 0, served = 0, failed = 0, stopped = 0; // the last two: answers 500, and 503
};
template <class Handler>
ends of_refusals() {
  ends seen;
  with_each_frame_refused<Handler>("/soon", [&seen](const auto& f) {
    if (f.broken || f.got.empty()) { // no frame for a request, or within a send
      ++seen.broken;
      return;
    }
    // Both are answered: with 500 when the handler couldn't be started, and the second with 503
    // when the held answer before it got no frame for its send.
    ++seen.served;
    const std::size_t failed = count(f.got, "HTTP/1.1 500 ");
    seen.failed += static_cast<int>(failed);
    const std::size_t stopped = count(f.got, "HTTP/1.1 503 ");
    seen.stopped += static_cast<int>(stopped);
    CHECK_EQ(count(f.got, "HTTP/1.1 "), 2u);
    CHECK_EQ(count(f.got, " done"), count(f.got, "HTTP/1.1 200 "));
    CHECK_EQ(count(f.got, " done") + failed + stopped, 2u);
    if (f.at("/now") != std::string::npos)
      CHECK(f.at("/now") < f.got.rfind("HTTP/1.1 "));
  });
  return seen;
}

// --- random pipelines --------------------------------------------------------------------------

// How often each thing came in a search.
struct cells {
  int all = 0, cut = 0, stopped = 0, kept = 0, kept_and_cut = 0;
};

// The body of a chunked answer at the start of `rest`, which is then what follows it; false when
// its end isn't there.
bool take_chunks(std::string_view& rest, std::string& body) {
  for (;;) {
    const std::size_t line = rest.find("\r\n");
    if (line == std::string_view::npos)
      return false;
    const std::size_t size = std::stoul(std::string(rest.substr(0, line)), nullptr, 16);
    if (rest.size() < line + 2 + size + 2)
      return false;
    body += rest.substr(line + 2, size);
    rest.remove_prefix(line + 2 + size + 2);
    if (size == 0)
      return true;
  }
}

// How many whole answers `got` has: each must be that of its request in `paths`, and what is
// behind them a part of the next one's.
std::size_t whole_answers(sim::trial& trial, std::string_view got,
                          const std::vector<std::string>& paths) {
  std::size_t whole = 0;
  while (!got.empty()) {
    trial.must(whole < paths.size(), "no more answers than requests");
    const std::string& path = paths[whole];
    trial.must(got.substr(0, 9) == std::string_view("HTTP/1.1 ").substr(0, got.size()),
               "answer {} begins where the one before it ends", whole);
    const std::size_t end = got.find("\r\n\r\n");
    if (end == std::string_view::npos)
      break;
    const std::string_view head = got.substr(0, end + 2);
    std::string_view rest = got.substr(end + 4);
    const bool threw = path.starts_with("/throws");
    const std::string want =
        threw ? "" : path + (path.starts_with("/long") ? std::string(3000, '-') : "") + " done";
    trial.must(head.substr(9, 3) == (threw ? "500" : "200"), "answer {} has its status", whole);
    std::string body;
    constexpr std::string_view length = "Content-Length: ";
    if (const std::size_t at = head.find(length); at != std::string_view::npos) {
      const std::size_t size = std::stoul(std::string(head.substr(at + length.size())));
      body = rest.substr(0, size);
      if (body.size() < size) {
        trial.must(want.starts_with(body), "what there is of answer {} is its own", whole);
        break;
      }
      rest.remove_prefix(size);
    } else if (!take_chunks(rest, body)) {
      break;
    }
    trial.must(body == want, "answer {} is that of {}", whole, path);
    got = rest;
    ++whole;
  }
  return whole;
}

// Up to eight requests at once, a client that reads at once, later or too late, over a wire that
// holds little or much, and a server that may stop at any time.
template <class Handler>
void any_pipeline(sim::trial& trial, std::reference_wrapper<cells> seen) {
  std::vector<const char*> kinds{"/now",        "/long",       "/soon", "/throws",
                                 "/keeps/long", "/keeps/soon", "/reads"};
  if constexpr (std::is_same_v<Handler, mixes>)
    kinds.insert(kinds.end(), {"/s/now", "/s/soon", "/s/react"});
  const auto below = [&](std::uint32_t n) {
    return static_cast<std::uint32_t>(trial.dice().below(n));
  };
  std::string text;
  std::vector<std::string> paths;
  for (std::uint32_t left = 2 + below(7); left != 0; --left) {
    // The first may not wait for the client to have read an answer before it.
    const std::uint32_t drawn = below(static_cast<std::uint32_t>(kinds.size()) + 1);
    const std::string kind = paths.empty()           ? "/now"
                             : drawn == kinds.size() ? "/react"
                                                     : kinds[drawn];
    // Numbered, so that no two answers are the same.
    paths.push_back(kind + "?" + std::to_string(paths.size()));
    text += kind == "/reads" ? post(paths.back(), 1 + below(300))
            : below(2) == 0  ? long_get(paths.back())
                             : get(paths.back());
  }
  held_twin<Handler> f;
  f.cfg.write_timeout = seconds(1);
  f.wire.capacity = std::vector<std::uint32_t>{300, 4000, 65536}[below(3)];
  const std::uint32_t reads = below(3);
  const duration pause = reads == 0   ? duration{}
                         : reads == 1 ? trial.between(milliseconds(1), milliseconds(50))
                                      : seconds(3);
  if (below(3) == 0)
    f.stop_after = trial.between(microseconds(1), reads == 2 ? seconds(2) : milliseconds(10));
  for (const std::string& path : paths)
    trial.note("asks for {}", path);
  trial.note("the wire holds {}, the client reads after {}, the server stops after {} (0: never)",
             f.wire.capacity, pause, f.stop_after);
  f.ask(text, pause);
  trial.note("{} bytes came, {} after the first, {} handlers", f.got.size(), f.ended - f.first,
             f.h.calls);
  const std::size_t whole = whole_answers(trial, f.got, paths);
  // A client that writes more than the wire holds before it reads can wait for the server while
  // that waits for it.
  if (reads != 2 && f.stop_after.ns == 0 && text.size() <= f.wire.capacity) {
    trial.must(whole == paths.size(), "{} of {} are answered", whole, paths.size());
    trial.must(!f.h.gave_up, "no handler waits in vain for the client to have an answer");
  }
  trial.must(f.resp_pool.in_use() == 0, "every response buffer is back");
  const bool kept = f.h.keeping.detached > 0;
  cells& all = seen;
  all.all += whole == paths.size();
  all.cut += whole < paths.size() && f.stop_after.ns == 0;
  all.stopped += whole < paths.size() && f.stop_after.ns != 0;
  all.kept += kept;
  all.kept_and_cut += kept && whole < paths.size();
}

template <class Handler>
void any_pipelines() {
  cells seen;
  CHECK(sim::search(400, any_pipeline<Handler>, std::ref(seen)));
  for (const int each : {seen.all, seen.cut, seen.stopped, seen.kept, seen.kept_and_cut})
    CHECK(each > 10);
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

TEST_CASE("http held: an answer is held for a request of sixteen fields, and not for one of more") {
  for (int fields : {16, 17, 100}) { // the Host is one of them
    std::string next = "GET /b HTTP/1.1\r\nHost: a\r\n";
    for (int i = 1; i < fields; ++i)
      next += "X: y\r\n";
    held_twin<waits> f;
    f.ask(get("/a") + next + "\r\n");
    CHECK_EQ(f.stats.batched, fields == 16 ? 1u : 0u);
    CHECK_EQ(count(f.got, "HTTP/1.1 200 OK\r\n"), 2u);
    CHECK(f.at("/a") < f.at("/b"));
  }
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
  is_cut<waits>(get("/stopped"), 2);
  is_cut<pulls>(get("/stopped"), 2);
  is_cut<lends>(get("/stopped"), 2);
  is_cut<mixes>(get("/stopped"), 2);
  is_cut<mixes>(get("/s/stopped"), 1); // its handler would come after the held answer
  is_cut<waits>(get("/stopped"), 2, milliseconds(500));
  is_cut<mixes>(get("/s/stopped"), 1, milliseconds(500));
}

TEST_CASE("http held: when the held answer can't be sent, a handler may have taken the request's "
          "buffer") {
  is_cut_without_its_buffer<waits>();
  is_cut_without_its_buffer<pulls>();
  is_cut_without_its_buffer<lends>();
  is_cut_without_its_buffer<mixes>();
}

TEST_CASE("http held: a handler reads its body while the held answer is on its way") {
  const auto reads = [](auto f) {
    f->wire.capacity = 500;
    f->ask(get("/long") + post("/reads", 600) + get("/last"), milliseconds(100));
    CHECK_EQ(count(f->got, "HTTP/1.1 200 OK\r\n"), 3u);
    CHECK_EQ(f->h.read, 600u);
    CHECK(f->at("/reads") < f->at("/last"));
    CHECK(f->at("/last") != std::string::npos);
  };
  held_twin<waits> buffered;
  reads(&buffered);
  held_twin<pulls> pulled;
  reads(&pulled);
}

TEST_CASE("http held: a handler that throws while the held answer is on its way has its 500 behind "
          "it") {
  held_twin<waits> f;
  f.wire.capacity = 500;
  f.ask(get("/long") + get("/throws") + get("/last"), milliseconds(100));
  CHECK(f.got.find(" doneHTTP/1.1 500 ") != std::string::npos);
  CHECK(f.got.find("HTTP/1.1 500 ") < f.at("/last"));
  CHECK(f.at("/last") != std::string::npos);
}

TEST_CASE("http held: a HEAD, a last request and a bad one are answered behind a held answer that "
          "has left") {
  held_twin<waits> f;
  f.ask(get("/now") + "HEAD /wait HTTP/1.1\r\nHost: a\r\n\r\n" + get("/last"));
  CHECK_EQ(count(f.got, "HTTP/1.1 200 OK\r\n"), 3u);
  CHECK(f.first - f.asked < milliseconds(1));
  CHECK_EQ(count(f.got, " done"), 2u);

  held_twin<waits> last;
  last.ask(get("/now") + "GET /wait HTTP/1.1\r\nHost: a\r\nConnection: close\r\n\r\n" + get("/no"));
  CHECK_EQ(count(last.got, "HTTP/1.1 200 OK\r\n"), 2u);
  CHECK(last.got.ends_with("/wait done"));

  held_twin<waits> bad;
  bad.ask(get("/now") + get("/wait") + "no request\r\n\r\n");
  CHECK_EQ(count(bad.got, "HTTP/1.1 200 OK\r\n"), 2u);
  CHECK(bad.at("/wait") < bad.got.find("HTTP/1.1 400 "));
  CHECK(bad.got.find("HTTP/1.1 400 ") != std::string::npos);
}

TEST_CASE("http held: an answer with the last response buffer isn't held") {
  shares_the_last_buffer<plain>("/b");
  shares_the_last_buffer<waits>("/soon");
  shares_the_last_buffer<pulls>("/soon");
  shares_the_last_buffer<mixes>("/soon");
  shares_the_last_buffer<mixes>("/s/soon");
}

TEST_CASE("http held: with any one frame refused, a held answer is lost only with its connection") {
  // Served: a refused frame of either request's watch, and of the held answer's send, without
  // which that answer leaves with the next one's 503; and none.
  const ends tasks = of_refusals<waits>();
  CHECK_EQ(tasks.stopped, 1);
  CHECK(tasks.served >= 4);
  if constexpr (!vtr::testing::elides_awaited_frames)
    CHECK(tasks.broken > 0); // a connection's own can be refused
  // The server's own frame around an awaiter isn't the handler's: no 500 for want of it.
  const ends awaiters = of_refusals<lends>();
  CHECK_EQ(awaiters.failed, tasks.failed);
  CHECK_EQ(awaiters.served, tasks.served + 1);
  CHECK_EQ(awaiters.stopped, 1);

  // A handler that ends at once when it is stopped has written nothing: no 200 says so.
  CHECK_EQ(of_refusals<obeys>().stopped, 1);
  CHECK_EQ(of_refusals<lent<obeys>>().stopped, 1);

  // A streamed request that has no answer of its own.
  with_each_frame_refused<mixes>("/s/abort", [](const auto& f) {
    if (!f.broken)
      CHECK(f.at("/now") != std::string::npos || count(f.got, "HTTP/1.1 500 ") == 1);
  });
}

TEST_CASE("http held: with any one frame refused, no handler waits for a client that waits for the "
          "held answer") {
  const auto soon = [](const auto& f) { CHECK(f.ended - f.asked < seconds(1)); };
  with_each_frame_refused<waits>("/react", soon);
  with_each_frame_refused<pulls>("/react", soon);
  with_each_frame_refused<lends>("/react", soon);
}

TEST_CASE("http held: random pipelines are answered whole and in order, up to a cut") {
  any_pipelines<waits>();
  any_pipelines<pulls>();
  any_pipelines<lends>();
  any_pipelines<mixes>();
}
