// The read that waits beside a handler stays under way when the answer goes, and is the next
// request's (peer_watch in vtr/http/server.hpp): what it saves, when it is not kept, and each way
// in which it can end, while the answer is on its way and after. The test plays the client and the
// system.
#include "one_connection.hpp"
#include <algorithm>
#include <functional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>
#include <vtr/sim/search.hpp>

namespace {

// Waits a millisecond or for its stop, and answers "done"; some targets answer otherwise.
struct waits_h {
  exec::executor* ex = nullptr;
  unsigned calls = 0;
  bool stopped = false;
  task<void> operator()(const http::request& rq, http::response& rs) {
    ++calls;
    stopped = !(co_await ex->sleep_for(milliseconds(1), rq.stop())).has_value();
    if (rq.target() == "/throws")
      throw std::runtime_error("after a wait");
    if (rq.target() == "/600")
      rs.status = 600; // no status: a 500 in its place
    if (rq.target() == "/close")
      rs.close = true;
    (void)rs.write("done");
  }
};
// The same, for a handler that pulls: one piece of the body, however much there is.
struct pulls_h : waits_h {
  static constexpr bool pulls_body = true;
  task<void> operator()(const http::request& rq, http::response& rs) {
    if (rq.streamed_body() != nullptr)
      (void)co_await rq.streamed_body()->read();
    co_await waits_h::operator()(rq, rs);
  }
};
// The same, for a mixed handler: a POST is streamed.
struct mixes_h : waits_h {
  using waits_h::operator();
  bool streams(const http::request_head& head) const noexcept { return head.method == "POST"; }
  template <class Body, class Out>
  task<void> stream(const http::request_head& head, Body& body, Out& out) {
    ++calls;
    std::string said = "done";
    if (head.target != "/")
      said += head.target;
    (void)co_await body.read();
    (void)co_await ex->sleep_for(milliseconds(1));
    (void)co_await out.write(said);
  }
};
// Takes the connection's buffer before anything waits.
struct takes_h : waits_h {
  http::retention_budget budget{std::uint64_t{1} << 20};
  http::retained taken;
  task<void> operator()(const http::request& rq, http::response& rs) {
    taken = {}; // the last one's
    taken = rq.detach(budget);
    return waits_h::operator()(rq, rs);
  }
};

std::string get(std::string_view target = "/", std::string_view version = "1.1") {
  return "GET " + std::string(target) + " HTTP/" + std::string(version) + "\r\nHost: a\r\n\r\n";
}
std::string post(std::string_view body) {
  return "POST / HTTP/1.1\r\nHost: a\r\nContent-Length: " + std::to_string(body.size()) +
         "\r\n\r\n" + std::string(body);
}

// Leaves what is pulled of a body to http, which reads it away behind the handler.
struct ignores_h : waits_h {
  static constexpr bool pulls_body = true;
};

// Keeps each frame that has ended, so that a later write into it shows.
struct ended_frames : frame_set {
  static constexpr std::byte ended{0};                            // (a flag that is set shows)
  std::vector<std::pair<std::span<std::byte>, std::size_t>> gone; // each with its alignment
  ended_frames() { gone.reserve(1000); }
  ended_frames(const ended_frames&) = delete;
  ended_frames& operator=(const ended_frames&) = delete;
  ~ended_frames() {
    for (const auto& [frame, align] : gone)
      alloc::default_pool::deallocate(frame.data(), frame.size(), align);
  }
  void deallocate(void* frame, std::size_t size, std::size_t align = alloc::natural) noexcept {
    ++frees;
    gone.emplace_back(std::span(static_cast<std::byte*>(frame), size), align);
    std::ranges::fill(gone.back().first, ended);
  }
  [[nodiscard]] bool untouched() const {
    return std::ranges::all_of(gone, [](const auto& one) {
      return std::ranges::all_of(one.first, [](std::byte b) { return b == ended; });
    });
  }
};

template <class Handler, std::size_t Buffers = 1, class Frames = frame_set>
struct kept_twin : one_connection<Handler, Buffers, Frames> {
  using base = one_connection<Handler, Buffers, Frames>;
  using base::cfg;
  using base::on;
  using base::world;
  std::string first; // what `on` has of it is a view

  explicit kept_twin(std::string request = get()) : base({}), first(std::move(request)) {
    on.comes = first;
    cfg.linger = {};
  }
  // The first request's handler has ended, and its answer waits for the system to take it.
  void answer_on_its_way() {
    on.writes_wait = true;
    this->begin();
    this->run_for(milliseconds(5));
    REQUIRE(on.writing);
  }
  void answer_goes() {
    on.writes_wait = false;
    on.take_write();
    this->run_for(milliseconds(5));
  }
  [[nodiscard]] std::size_t answers() const { return count(on.went, "\r\n\r\ndone"); }
};

template <class Handler>
void check_one_read_each() {
  kept_twin<Handler> one;
  one.cfg.idle_timeout = seconds(2);
  one.begin();
  const std::string next = get();
  for (std::size_t n = 1; n <= 5; ++n) {
    one.run_for(milliseconds(5));
    CHECK_EQ(one.answers(), n);
    CHECK_EQ(one.on.reads, n + 1); // each request's, and the one that waits
    CHECK(one.on.reading);
    if (n < 5)
      one.on.comes = next;
  }
  CHECK_EQ(one.on.cancels, 0u);
  // The client is quiet: its time begins with the last answer, and nobody is told of it.
  const std::size_t sent = one.on.went.size();
  one.run_for(milliseconds(1950));
  CHECK(!one.ended());
  one.run_for(milliseconds(100));
  CHECK(one.ended());
  CHECK_EQ(one.on.cancels, 1u);
  CHECK_EQ(one.on.went.size(), sent);
  CHECK_EQ(one.stats.timeouts, 0u);
  CHECK_EQ(one.stats.pipelined, 0u);
  one.serving.reset();
  one.check_all_back();
}

template <class Handler>
void check_body_is_no_request() {
  const std::string body = get();
  kept_twin<Handler> one(post(body));
  one.begin();
  one.run_for(milliseconds(5));
  const std::string next = get();
  one.on.comes = next;
  one.run_for(milliseconds(5));
  CHECK_EQ(one.handler.calls, 2u);
  CHECK_EQ(one.answers(), 2u);
  CHECK(!one.ended());
}

// What the client, or the server, does in the end, and how often it came upon what a search is for.
enum class last_act : std::uint8_t { nothing, closes, resets, stops };
struct cells {
  int beside[4] = {};  // while an answer waited, with a read kept beside it: for each last act
  int pieces = 0;      // the same, for a part of what the client sends
  int all_whole = 0;   // runs in which each request was answered
  int cut_between = 0; // and not, by a reset or the stop
  int quiet = 0;       // turns in which the connection had given its buffer back
};
// Each request names itself in its answer. Some handlers end at once (/now), and a POST's body is a
// request whose answer nobody may ever see.
template <class Base>
struct named : Base {
  task<void> operator()(const http::request& rq, http::response& rs) {
    const std::string name(rq.target());
    if (name.starts_with("/now"))
      ++this->calls;
    else
      co_await Base::operator()(rq, rs);
    if (rs.body_size() == 0)
      (void)rs.write("done");
    (void)rs.write(name);
  }
};
// The names in the answers, in their order. Anything else with a status of 200 has none.
std::string names_in(std::string_view went) {
  std::string names;
  for (std::size_t at = went.find("done"); at != went.npos; at = went.find("done", at)) {
    at += 4;
    while (at < went.size() && (went[at] == '/' || (went[at] >= 'a' && went[at] <= 'z') ||
                                (went[at] >= '0' && went[at] <= '9')))
      names += went[at++];
  }
  return names;
}

// Up to eight requests that come in pieces, at any time; answers that the system takes at any time;
// and an end at any time. Forgiven: a reset may leave out the last requests, and the stop those
// that no handler had; a client that closes in the middle of one gets no answer to it.
template <class Handler>
void any_connection(sim::trial& trial, std::reference_wrapper<cells> seen) {
  const auto below = [&](std::uint32_t n) {
    return static_cast<std::uint32_t>(trial.dice().below(n));
  };
  std::string text, whole_names;
  std::vector<std::pair<std::size_t, std::string>> ends; // each request's last byte, its name
  for (std::uint32_t n = 0, most = 1 + below(8); n < most; ++n) {
    const std::string name = (below(3) == 0 ? "/now" : "/waits") + std::to_string(n);
    if (below(3) == 0) {
      const std::string body = get("/evil");
      text += "POST " + name +
              " HTTP/1.1\r\nHost: a\r\nContent-Length: " + std::to_string(body.size()) +
              "\r\n\r\n" + body;
    } else {
      text += get(name);
    }
    ends.emplace_back(text.size(), name);
  }
  const auto act = static_cast<last_act>(below(4));
  const std::size_t sent_at_all = act == last_act::nothing ? text.size()
                                  : below(2) == 0          ? text.size()
                                                  : below(static_cast<std::uint32_t>(text.size()));
  trial.note("{} bytes of {} requests are sent, and then act {}", sent_at_all, ends.size(),
             static_cast<int>(act));

  kept_twin<Handler> one("");
  cells& all = seen;
  one.begin();
  std::size_t sent = 0;
  bool acted = act == last_act::nothing;
  for (int turn = 0; turn < 2000 && !one.ended() && !(acted && sent == sent_at_all); ++turn) {
    one.on.writes_wait = below(4) != 0;
    const bool beside = one.on.writing && one.on.reading;
    // All that one turn has happens before the system tells of any of it. A client closes behind
    // what it sends; a reset and the stop come at any time.
    if (!acted && below(4) == 0 &&
        (act >= last_act::resets || (one.on.comes.empty() && sent == sent_at_all))) {
      acted = true;
      all.beside[static_cast<int>(act)] += beside;
      trial.note("the act{}", beside ? ", beside an answer" : "");
      one.on.closed = act == last_act::closes;
      one.on.reset = act == last_act::resets;
      if (act == last_act::stops)
        one.stop.request_cancel();
    }
    if (below(3) == 0)
      one.on.take_write();
    if (one.on.comes.empty() && sent < sent_at_all && below(3) == 0) {
      // Mostly to the end of a request: only behind one that is whole does a read stay.
      std::size_t size = 1 + below(below(2) == 0 ? 40 : 400);
      if (below(4) != 0)
        size =
            std::ranges::upper_bound(ends, sent, {}, [](const auto& e) { return e.first; })->first -
            sent;
      size = std::min(size, sent_at_all - sent);
      one.on.comes = std::string_view(text).substr(sent, size);
      sent += size;
      all.pieces += beside;
      trial.note("{} bytes come{}", size, beside ? ", beside an answer" : "");
    }
    one.run_for(milliseconds(below(3)));
    if constexpr (http::resting_handler<Handler>)
      all.quiet += !one.conn_pool.try_acquire().empty();
  }
  for (int n = 0; n < 50; ++n) { // all goes now
    one.on.writes_wait = false;
    one.on.take_write();
    one.run_for(milliseconds(5));
  }
  trial.must(one.ended() == (act != last_act::nothing), "it ends with the act, and not before");
  const std::string got = names_in(one.on.went);
  trial.note("answered: {}", got);
  std::string want, came;
  for (const auto& [end, name] : ends) {
    want += name;
    if (end <= sent_at_all)
      came += name;
  }
  trial.must(want.starts_with(got), "the answers are the requests', in their order");
  if (act == last_act::nothing || act == last_act::closes)
    trial.must(got == came, "each request that came whole is answered: {}", came);
  if (act == last_act::stops)
    trial.must(std::ranges::count(got, '/') == static_cast<std::ptrdiff_t>(one.handler.calls),
               "each handler that ran before the stop has its answer");
  all.all_whole += got == want;
  all.cut_between += act >= last_act::resets && got.size() < came.size();
  one.serving.reset();
  one.on.kept.reset();
  trial.must(one.frames.in_use() == 0 && !one.conn_pool.try_acquire().empty() &&
                 !one.resp_pool.try_acquire().empty(),
             "all memory is back");
}
template <class Handler>
void any_connections() {
  cells seen;
  // (40,000 seeds of each kind found nothing, in 2 s.)
  CHECK(sim::search(2000, any_connection<Handler>, std::ref(seen)));
  CHECK(seen.beside[static_cast<int>(last_act::closes)] > 5);
  CHECK(seen.beside[static_cast<int>(last_act::resets)] > 5);
  CHECK(seen.beside[static_cast<int>(last_act::stops)] > 5);
  CHECK(seen.pieces > 50);
  CHECK(seen.all_whole > 50);
  CHECK(seen.cut_between > 5);
  if constexpr (http::resting_handler<Handler>)
    CHECK(seen.quiet > 500);
}
// The same, giving the buffer back in most pauses.
template <class Base>
struct rests : named<Base> {
  [[nodiscard]] duration quiet_after() const noexcept { return milliseconds(2); }
};

// Whether the read waits on beside the first answer.
template <class Handler>
bool stays(std::string request, std::uint32_t requests = http::no_limit, bool stopped = false) {
  kept_twin<Handler> one(std::move(request));
  one.cfg.max_requests_per_connection = requests;
  one.on.writes_wait = true;
  one.begin();
  if (stopped) // while the handler waits
    one.stop.request_cancel();
  one.run_for(milliseconds(5));
  REQUIRE(one.on.writing);
  const bool kept = one.on.reading;
  CHECK_EQ(one.on.cancels != 0, !kept); // (a body's reader cancels one too)
  one.answer_goes();
  CHECK(one.on.went.starts_with("HTTP/1.1 "));
  return kept;
}

} // namespace

TEST_CASE("http kept read: each request of a handler that waits costs one read and no cancel") {
  check_one_read_each<waits_h>();
  check_one_read_each<pulls_h>();
  check_one_read_each<mixes_h>();
}
TEST_CASE("http kept read: it stays beside an answer that keeps the connection, and no other") {
  CHECK(stays<waits_h>(get()));
  CHECK(stays<waits_h>(post("body"))); // it was read before the handler
  CHECK(stays<pulls_h>(get()));
  CHECK(stays<mixes_h>(get()));
  CHECK(!stays<pulls_h>(post("body"))); // a part may be left
  CHECK(!stays<waits_h>(get("/throws")));
  CHECK(!stays<waits_h>(get("/close")));
  CHECK(!stays<waits_h>(get("/", "1.0")));
  CHECK(!stays<waits_h>(get(), 1)); // the connection's last
  CHECK(!stays<waits_h>(get(), http::no_limit, true));
}
TEST_CASE("http kept read: an answer that can't be made after all ends it, and its buffer may "
          "carry the error") {
  kept_twin<waits_h> one(get("/600"));
  one.answer_on_its_way();
  CHECK(!one.on.reading);
  CHECK_EQ(one.on.cancels, 1u);
  one.answer_goes();
  CHECK(one.on.went.starts_with("HTTP/1.1 500 "));
  CHECK(one.ended());
}
TEST_CASE("http kept read: a body that is a request itself is served as a body") {
  check_body_is_no_request<waits_h>();
  check_body_is_no_request<pulls_h>();
  check_body_is_no_request<mixes_h>();
}
TEST_CASE("http kept read: a body that comes after its handler has ended is read away, and is no "
          "request") {
  const std::string body = get();
  kept_twin<ignores_h> one(post(body).substr(0, post(body).size() - body.size()));
  one.begin();
  one.run_for(milliseconds(5));
  REQUIRE(one.on.reading); // for the body
  CHECK_EQ(one.answers(), 0u);
  one.on.comes = body;
  one.run_for(milliseconds(5));
  CHECK_EQ(one.handler.calls, 1u);
  CHECK_EQ(one.answers(), 1u);
  const std::string next = get();
  one.on.comes = next;
  one.run_for(milliseconds(5));
  CHECK_EQ(one.handler.calls, 2u);
  CHECK_EQ(one.answers(), 2u);
}
TEST_CASE("http kept read: a handler that took the buffer before it waited is followed by the next "
          "request") {
  kept_twin<takes_h, 3> one;
  one.begin();
  const std::string next = get();
  for (unsigned n = 1; n <= 3; ++n) {
    one.run_for(milliseconds(5));
    CHECK_EQ(one.answers(), n);
    CHECK(static_cast<bool>(one.handler.taken));
    one.on.comes = next;
  }
}
TEST_CASE("http kept read: a request that comes while the answer goes out is the next one") {
  kept_twin<waits_h> one;
  one.answer_on_its_way();
  const std::string two = get() + get("/close");
  one.on.comes = two;
  one.run_for(milliseconds(5));
  CHECK(!one.on.reading); // it has ended, and nobody begins another
  CHECK_EQ(one.handler.calls, 1u);
  one.answer_goes();
  one.run_for(milliseconds(5));
  CHECK_EQ(one.answers(), 3u);
  CHECK(one.ended());
}
TEST_CASE("http kept read: a part of a head that comes while the answer goes out has the head's "
          "time from the answer on") {
  for (const bool whole : {false, true}) {
    kept_twin<waits_h> one;
    one.cfg.head_timeout = seconds(1);
    one.answer_on_its_way();
    const std::string next = get();
    one.on.comes = std::string_view(next).substr(0, 9);
    one.run_for(seconds(3));
    one.answer_goes();
    one.run_for(milliseconds(900));
    CHECK(!one.ended());
    if (whole)
      one.on.comes = std::string_view(next).substr(9);
    one.run_for(milliseconds(200));
    CHECK_EQ(one.ended(), !whole);
    CHECK_EQ(one.answers(), whole ? 2u : 1u);
    CHECK_EQ(count(one.on.went, "HTTP/1.1 408 "), whole ? 0u : 1u);
  }
}
TEST_CASE("http kept read: a client that closes its side while the answer goes out gets it whole") {
  kept_twin<waits_h> one;
  one.answer_on_its_way();
  one.on.closed = true;
  one.run_for(milliseconds(5));
  CHECK(!one.ended());
  const unsigned reads = one.on.reads;
  one.answer_goes();
  CHECK(one.ended());
  CHECK_EQ(one.answers(), 1u);
  CHECK_EQ(one.on.reads, reads); // the end was seen already
  CHECK(!one.handler.stopped);
}
TEST_CASE("http kept read: a client that resets while the answer goes out ends the connection") {
  for (const bool behind : {false, true}) { // the reset, and a write that is taken nevertheless
    kept_twin<waits_h> one;
    one.answer_on_its_way();
    one.on.reset = true;
    one.run_for(milliseconds(5));
    CHECK(!one.ended());
    one.on.reset = !behind;
    one.answer_goes();
    CHECK(one.ended());
    one.serving.reset();
    one.check_all_back();
  }
}
TEST_CASE("http kept read: a send that fails ends it") {
  kept_twin<waits_h> one;
  one.answer_on_its_way();
  one.on.reset = true; // the write hears of it first
  one.on.take_write();
  one.on.reset = false;
  one.run_for(milliseconds(5));
  CHECK(one.ended());
  CHECK_EQ(one.on.cancels, 1u);
  one.serving.reset();
  one.check_all_back();
}
TEST_CASE("http kept read: the server's stop while the answer goes out leaves it whole, and then "
          "ends the connection") {
  kept_twin<waits_h> one;
  one.answer_on_its_way();
  one.stop.request_cancel();
  one.run_for(milliseconds(5));
  CHECK(!one.ended());
  CHECK(one.on.reading); // the answer first
  one.answer_goes();
  CHECK(one.ended());
  CHECK_EQ(one.answers(), 1u);
  CHECK_EQ(one.on.cancels, 1u);
}
TEST_CASE("http kept read: what comes while the last answer's read is ended is discarded") {
  for (const bool failed : {false, true}) { // the stop, or a send that fails
    kept_twin<waits_h> one;
    one.cfg.linger = milliseconds(100);
    one.answer_on_its_way();
    one.on.writes_wait = false;
    if (failed)
      one.on.reset = true;
    else
      one.stop.request_cancel();
    one.on.take_write(); // the read is canceled, and the system hasn't said so yet
    one.on.reset = false;
    REQUIRE(one.on.reading);
    CHECK(one.conn_pool.try_acquire().empty()); // the read's, and nobody else's
    const std::string next = get();
    one.on.comes = next;
    one.run_for(milliseconds(50));
    CHECK_EQ(one.handler.calls, 1u);
    CHECK_EQ(one.on.reads, 3u); // the first, the kept one, and the drain
    one.run_for(milliseconds(100));
    CHECK(one.ended());
    one.serving.reset();
    one.check_all_back();
  }
}
TEST_CASE("http kept read: the server's stop ends a quiet connection at once") {
  kept_twin<waits_h> one;
  one.cfg.linger = seconds(1); // ends with the stop
  one.begin();
  one.run_for(milliseconds(5));
  one.stop.request_cancel();
  one.run_for(milliseconds(2));
  CHECK(one.ended());
  CHECK_EQ(one.answers(), 1u);
}
TEST_CASE("http kept read: an answer that nobody takes ends at its time, or at the cut, and the "
          "read with it") {
  for (const bool cuts : {false, true}) {
    io::cancel_source cut;
    kept_twin<waits_h> one;
    one.cfg.cut = cut.token();
    one.cfg.write_timeout = milliseconds(200);
    one.answer_on_its_way();
    REQUIRE(one.on.reading);
    if (cuts)
      cut.request_cancel();
    one.run_for(milliseconds(cuts ? 5 : 190));
    CHECK_EQ(one.ended(), cuts);
    one.run_for(milliseconds(50));
    CHECK(one.ended());
    CHECK(!one.on.writing);
    CHECK_EQ(one.on.cancels, 1u);
    CHECK(one.on.kept.empty());
    one.serving.reset();
    one.check_all_back();
  }
}
TEST_CASE("http kept read: a connection that goes while its read is being ended leaves it the "
          "buffer") {
  { // behind the last answer
    kept_twin<waits_h> one;
    one.answer_on_its_way();
    one.stop.request_cancel();
    one.on.writes_wait = false;
    one.on.take_write();
    REQUIRE(!one.ended());
    REQUIRE(one.on.reading);
    one.serving.reset();
    one.check_kept();
  }
  { // in front of an error, which may need that buffer
    kept_twin<waits_h> one(get("/600"));
    one.begin();
    (void)one.world.run_until([&] { return one.handler.calls == 1 && one.ended(); },
                              milliseconds(5)); // nobody tells the read of its cancellation
    REQUIRE(!one.ended());
    REQUIRE(one.on.reading);
    CHECK(one.on.went.empty());
    one.serving.reset();
    one.check_kept();
  }
}
TEST_CASE("http kept read: a cut alone leaves a quiet connection its idle time") {
  io::cancel_source cut;
  kept_twin<waits_h> one;
  one.cfg.cut = cut.token();
  one.cfg.idle_timeout = seconds(2);
  one.begin();
  one.run_for(milliseconds(5));
  cut.request_cancel();
  one.run_for(milliseconds(1900));
  CHECK(!one.ended());
  one.run_for(milliseconds(200));
  CHECK(one.ended());
  CHECK_EQ(one.answers(), 1u);
}
TEST_CASE("http kept read: a request that comes with the idle time's end, or with the stop, is "
          "answered") {
  for (const bool stop : {false, true}) {
    kept_twin<waits_h> one;
    one.cfg.idle_timeout = seconds(2);
    one.begin();
    one.run_for(milliseconds(5));
    if (stop)
      one.stop.request_cancel();
    else // the time passes, and the system says nothing of it yet
      (void)one.world.run_until([] { return false; }, seconds(3));
    const std::string next = get();
    one.on.comes = next;
    one.run_for(milliseconds(5));
    CHECK_EQ(one.on.cancels, stop ? 2u : 1u); // (with the stop, the second request's too)
    CHECK_EQ(one.answers(), 2u);
    CHECK_EQ(one.ended(), stop);
  }
}
TEST_CASE("http kept read: behind a request that leaves one byte of the buffer, or none, the next "
          "one is whole") {
  const std::size_t head = post("").size() + 4; // (the length has five digits)
  for (const std::size_t left : {2u, 1u, 0u}) {
    kept_twin<waits_h> one(post(std::string(16384 - head - left, 'b')));
    REQUIRE(one.first.size() == 16384 - left);
    one.begin();
    one.run_for(milliseconds(5));
    CHECK_EQ(one.answers(), 1u);
    const std::string next = get();
    one.on.comes = next;
    one.run_for(milliseconds(5));
    CHECK_EQ(one.answers(), 2u);
    CHECK_EQ(one.on.reads, left == 0 ? 3u : 4u); // the rest of it comes by another read
  }
}
TEST_CASE("http kept read: a connection that is destroyed while its answer goes out, or after, "
          "leaves the buffer to the read") {
  for (const bool gone : {false, true}) {
    kept_twin<waits_h> one;
    one.answer_on_its_way();
    if (gone)
      one.answer_goes();
    REQUIRE(one.on.reading);
    one.serving.reset();
    CHECK_EQ(one.on.kept_write.empty(), gone);
    one.on.kept_write.reset();
    one.check_kept();
  }
}
TEST_CASE("http kept read: with any one block refused, a connection's answers are whole and its "
          "memory comes back") {
  const auto each = []<class Handler>(std::type_identity<Handler>) {
    for (std::size_t nth = 0;; ++nth) {
      REQUIRE(nth < 100);
      kept_twin<Handler> one;
      one.frames.refuse_after = nth;
      one.frames.refusals = 1;
      const std::string next = get();
      try {
        one.begin();
        one.run_for(milliseconds(5));
        one.on.comes = next;
        one.run_for(milliseconds(5));
      } catch (const vtr::out_of_space&) { // the connection's own frame
      }
      const bool refused = one.frames.refused != 0;
      const std::size_t said = count(one.on.went, "HTTP/1.1 200 ");
      CHECK_EQ(one.answers(), said);
      if (!refused)
        CHECK_EQ(said, 2u);
      one.serving.reset();
      if (one.on.kept.empty())
        one.check_all_back();
      else
        one.check_kept();
      if (!refused)
        break;
    }
  };
  each(std::type_identity<waits_h>{});
  each(std::type_identity<pulls_h>{});
  each(std::type_identity<mixes_h>{});
}
TEST_CASE("http kept read: a refused block ends the read, and then run(), and leaves the "
          "connection's read to nobody") {
  // As a server's task, which catches the refusal and closes the stream beside the connection.
  unsigned under_way = 0;
  for (std::size_t nth = 0; nth < 30; ++nth) {
    kept_twin<waits_h> one;
    one.frames.refuse_after = nth;
    one.frames.refusals = 1;
    keeping_stream stream(one.on);
    http::connection<keeping_stream, exec::executor, waits_h, frame_set> c(
        stream, one.world.ex, one.conn_pool, one.resp_pool, one.handler, one.cfg, one.stats,
        one.frames, one.memory);
    std::optional<task<void>> run;
    try {
      run.emplace(c.run(one.stop.token()));
    } catch (const vtr::out_of_space&) {
      continue;
    }
    run->handle().resume();
    (void)one.world.run_until([&] { return run->handle().done() || one.on.poll(); },
                              milliseconds(5));
    const bool refused = run->handle().done();
    if (refused) {
      CHECK(!one.on.reading);
      CHECK(run->handle().promise().failure != nullptr); // the refusal goes on
      under_way += one.on.cancels;
    }
    run.reset(); // where nothing ended it: given up here, and the connection is still there
    CHECK(!one.on.reading);
    CHECK_EQ(one.on.kept.empty(), refused);
    one.on.kept.reset();
    one.check_all_back();
  }
  if (!vtr::testing::elides_awaited_frames) // (Clang has no frame there to refuse)
    CHECK(under_way > 0);
}
TEST_CASE("http kept read: a client that goes behind a handler touches nothing that the handler's "
          "frames had") {
  { // while the answer goes out
    kept_twin<waits_h, 1, ended_frames> one;
    one.answer_on_its_way();
    one.on.reset = true;
    REQUIRE(one.on.poll()); // the read
    CHECK(one.frames.untouched());
    one.answer_goes();
    CHECK(one.ended());
  }
  // While a refused block ends the connection, and its read before it.
  unsigned under_way = 0;
  for (std::size_t nth = 0; nth < 30; ++nth) {
    kept_twin<waits_h, 1, ended_frames> one;
    one.frames.refuse_after = nth;
    one.frames.refusals = 1;
    try {
      one.begin();
    } catch (const vtr::out_of_space&) { // the connection's own frame
      continue;
    }
    (void)one.world.run_until([&] { return one.ended(); }, milliseconds(5));
    if (one.frames.refused != 0 && one.on.reading) {
      ++under_way;
      one.on.reset = true;
      REQUIRE(one.on.poll());
      CHECK(one.ended());
    }
    CHECK(one.frames.untouched());
  }
  if (!vtr::testing::elides_awaited_frames) // (Clang has no frame there to refuse)
    CHECK(under_way > 0);
}
TEST_CASE("http kept read: whatever comes at whatever time, each request has its own answer, in "
          "order") {
  any_connections<named<waits_h>>();
  any_connections<named<pulls_h>>();
  any_connections<named<mixes_h>>();
}
TEST_CASE("http kept read: the same for a connection that gives its buffer back in the pauses") {
  any_connections<rests<waits_h>>();
  any_connections<rests<pulls_h>>();
  any_connections<rests<mixes_h>>();
}
