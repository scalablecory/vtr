// A streaming handler whose response buffers come from a source (vtr/http/sources.hpp):
// each write waits for the buffers it needs, under one write_timeout with its sends. Over
// simulated streams with a virtual clock.
#include "http_sources_fixture.hpp"
#include <functional>
#include <vtr/testing/testing.hpp>

namespace {
// The path picks what is written; `between` runs after the first write of a path that has
// two, for the test to change the source under the handler.
struct writing_handler {
  exec::executor* timers = nullptr;
  buffer_pool* leases = nullptr; // for the buffers a handler gives to write(lease)
  std::string big = std::string(10000, 'b');
  std::function<void()> between = [] {};
  std::vector<bool> results; // of every write, flush and finish
  std::vector<instant> times;
  bool note(bool ok) {
    results.push_back(ok);
    times.push_back(timers->now());
    return ok;
  }
  template <class Body, class Out>
  task<void> stream(const http::request_head& head, Body& body, Out& out) {
    if (head.target == "/big") { // three buffers
      note(co_await out.write(big));
    } else if (head.target == "/paced") { // longer than write_timeout between any two
      note(co_await out.write("one"));
      co_await timers->sleep_for(seconds(35));
      note(co_await out.flush());
      co_await timers->sleep_for(seconds(35));
      lease owned = leases->try_acquire(64);
      std::memcpy(owned.append(3).data(), "two", 3);
      note(co_await out.write(std::move(owned)));
      co_await timers->sleep_for(seconds(35));
      note(co_await out.write_borrowed(std::as_bytes(std::span("three", 5))));
      co_await timers->sleep_for(seconds(35));
      note(co_await out.finish());
    } else if (head.target == "/reads") { // a buffered write long before the body is read
      note(co_await out.write("one"));
      co_await timers->sleep_for(seconds(35));
      for (;;) {
        auto piece = co_await body.read();
        if (!piece || piece->empty())
          break;
      }
    } else if (head.target == "/two") {
      note(co_await out.write("one"));
      note(co_await out.flush());
      between();
      note(co_await out.write("two"));
    } else if (head.target == "/borrowed") {
      note(co_await out.write("one"));
      note(co_await out.flush());
      between();
      note(co_await out.write_borrowed(std::as_bytes(std::span(big))));
    } else if (head.target == "/length") {
      out.content_length = 5;
      note(co_await out.write("whole"));
      note(co_await out.flush());
      between();
      note(co_await out.finish());
    } else if (head.target == "/short") {
      out.content_length = 9;
      note(co_await out.write("whole"));
      note(co_await out.flush());
      note(co_await out.finish());
    } else if (head.target == "/trailers") {
      // Together with the last chunk they fit a buffer whole, not one with room kept for
      // a chunk's size line.
      const std::string value(1016, 'v'), longer(1017, 'v');
      for (const char* name : {"A", "B", "C"})
        (void)out.add_trailer(name, value);
      (void)out.add_trailer("D", longer);
      note(co_await out.write("one"));
      note(co_await out.flush());
      note(co_await out.finish());
    } else if (head.target == "/throw") {
      between();
      raise<vtr::io_failure>(errc::io_failure);
    }
  }
};

using fixed_responses = fixed_storage<4096, 1>;
template <class Responses = fixed_responses, std::uint32_t Requests = 1>
struct writing_lab : source_lab<writing_handler, fixed_storage<16384, Requests>, Responses> {
  writing_lab() {
    this->world.h.timers = &this->world.ex;
    this->world.h.leases = &this->world.client_pool;
  }
  [[nodiscard]] std::int64_t seconds_at(std::size_t which) {
    return (this->world.h.times.at(which) - this->began).ns / 1'000'000'000;
  }
  session& get(std::string_view path, std::string_view fields = "Connection: close\r\n") {
    std::string text = "GET ";
    text += path;
    text += " HTTP/1.1\r\nHost: example\r\n";
    text += fields;
    text += "\r\n";
    return this->open(text);
  }
};

// The bytes of a chunked response's chunks.
std::string unchunked(std::string_view reply) {
  std::string body;
  std::size_t at = reply.find("\r\n\r\n");
  if (at == std::string_view::npos)
    return body;
  at += 4;
  for (;;) {
    const std::size_t size = std::strtoul(std::string(reply.substr(at, 8)).c_str(), nullptr, 16);
    const std::size_t line = reply.find("\r\n", at);
    if (size == 0 || line == std::string_view::npos || line + 2 + size + 2 > reply.size())
      return body;
    body += reply.substr(line + 2, size);
    at = line + 2 + size + 2;
  }
}

template <class Lab>
void write_recovery() {
  Lab lab;
  lab.responses.exhaust();
  session& peer = lab.get("/big");
  lab.pass(seconds(1));
  const auto tries = lab.responses.failed_tries();
  lab.pass(seconds(20));
  CHECK_EQ(lab.responses.failed_tries(), tries);
  lab.responses.recover();
  REQUIRE(lab.ends(peer));
  CHECK_EQ(lab.ended_after(peer), 21);
  CHECK(unchunked(peer.reply) == lab.world.h.big);
  CHECK(peer.reply.ends_with("\r\n0\r\n\r\n"));
  CHECK(lab.storage_back());
}
} // namespace

TEST_CASE("http sources: a streaming write waits for a buffer until a lease goes back") {
  write_recovery<writing_lab<>>();
}

TEST_CASE("http sources: a streaming write waits until a refusing allocator recovers") {
  write_recovery<writing_lab<paged_storage<4096>>>();
}

TEST_CASE("http sources: a streaming write that finds no buffer fails at write_timeout") {
  writing_lab lab;
  lab.responses.exhaust();
  session& peer = lab.get("/big");
  REQUIRE(lab.ends(peer));
  CHECK_EQ(lab.ended_after(peer), 30);
  CHECK(peer.reply.empty());
  REQUIRE(lab.world.h.results.size() == 1);
  CHECK(!lab.world.h.results[0]);
  CHECK_EQ(lab.world.stats.timeouts, 1u);
}

TEST_CASE("http sources: every buffer of one streaming write shares its deadline") {
  writing_lab lab;
  lab.response_source.delay = seconds(20); // the second buffer would come at 40
  session& peer = lab.get("/big");
  REQUIRE(lab.ends(peer));
  REQUIRE(lab.world.h.results.size() == 1);
  CHECK(!lab.world.h.results[0]);
  CHECK_EQ(lab.seconds_at(0), 30);
  CHECK(!peer.reply.ends_with("\r\n0\r\n\r\n")); // cut short, never whole
  lab.pass(seconds(2));
  CHECK(lab.storage_back());
}

TEST_CASE("http sources: each streaming write, flush and finish has a deadline of its own") {
  writing_lab lab;
  lab.response_source.delay = seconds(20);
  session& peer = lab.get("/two");
  REQUIRE(lab.ends(peer));
  CHECK_EQ(count(peer.reply, "\r\n3\r\none\r\n"), 1u);
  CHECK(peer.reply.ends_with("\r\n3\r\ntwo\r\n0\r\n\r\n"));
  CHECK_EQ(lab.ended_after(peer), 40); // two waits, each within its write's thirty
  CHECK(lab.storage_back());
}

TEST_CASE("http sources: the time a streaming handler takes between its writes is its own") {
  writing_lab lab;
  session& peer = lab.get("/paced");
  REQUIRE(lab.ends(peer, seconds(300)));
  CHECK_EQ(lab.ended_after(peer), 140);
  CHECK_EQ(lab.world.h.results.size(), 5u);
  for (const bool sent : lab.world.h.results)
    CHECK(sent);
  CHECK(unchunked(peer.reply) == "onetwothree");
  CHECK(peer.reply.ends_with("\r\n0\r\n\r\n"));
  CHECK(lab.storage_back());
}

TEST_CASE("http sources: 100 Continue and a bad body's answer are no part of an older write") {
  writing_lab<fixed_storage<4096, 2>> lab;
  lab.world.cfg.body_timeout = seconds(100);
  session& waits = lab.open("POST /reads HTTP/1.1\r\nHost: example\r\nContent-Length: 5\r\n"
                            "Expect: 100-continue\r\nConnection: close\r\n\r\n");
  lab.pass(seconds(36));
  CHECK(waits.reply == "HTTP/1.1 100 Continue\r\n\r\n");
  lab.say(waits, "hello");
  REQUIRE(lab.ends(waits));
  CHECK(waits.reply.ends_with("\r\n\r\none"));
  session& wrong = lab.open("POST /reads HTTP/1.1\r\nHost: example\r\n"
                            "Transfer-Encoding: chunked\r\n\r\nno size\r\n");
  REQUIRE(lab.ends(wrong));
  CHECK(wrong.reply.starts_with("HTTP/1.1 400 Bad Request\r\n"));
  CHECK(lab.storage_back());
}

TEST_CASE("http sources: a borrowed streaming write waits, then sends the caller's bytes") {
  writing_lab lab;
  lab.world.h.between = [&] { lab.responses.exhaust(); };
  session& peer = lab.get("/borrowed");
  lab.pass(seconds(10));
  CHECK(!peer.ended);
  lab.responses.recover();
  REQUIRE(lab.ends(peer));
  CHECK_EQ(lab.ended_after(peer), 10);
  CHECK(unchunked(peer.reply) == "one" + lab.world.h.big);
  CHECK(lab.storage_back());
}

TEST_CASE("http sources: streaming connections that share one response buffer all finish") {
  writing_lab<fixed_responses, 4> lab; // each takes the buffer between the others' sends
  std::vector<session*> peers;
  for (int each = 0; each < 4; ++each)
    peers.push_back(&lab.get("/borrowed"));
  for (const session* peer : peers) {
    REQUIRE(lab.ends(*peer));
    CHECK(unchunked(peer->reply) == "one" + lab.world.h.big);
    CHECK(peer->reply.ends_with("\r\n0\r\n\r\n"));
  }
  CHECK_EQ(lab.world.stats.timeouts, 0u);
  CHECK(lab.storage_back());
}

namespace {
// One buffer, which another user takes the moment it goes back when `steal` is set.
struct stolen_storage {
  struct notifier {
    stolen_storage* self;
    void operator()() const noexcept {
      if (std::exchange(self->steal, false))
        self->held = self->pool.try_acquire();
      self->publish();
    }
  };
  explicit stolen_storage(notify_type notify) : publish(notify), pool(notifier{this}) {}
  notify_type publish;
  notifying_fixed_buffer_pool<4096, 1, notifier> pool;
  lease held;
  bool steal = false;
};
} // namespace

TEST_CASE("http sources: a borrowed streaming write waits for its table's buffer too") {
  writing_lab<stolen_storage> lab;
  lab.world.h.between = [&] { lab.responses.steal = true; };
  session& peer = lab.get("/borrowed"); // the write's first buffer is gone when it is back
  lab.pass(seconds(10));
  CHECK(!lab.responses.held.empty());
  CHECK(!peer.ended);
  lab.responses.held.reset();
  REQUIRE(lab.ends(peer));
  CHECK_EQ(lab.ended_after(peer), 10);
  CHECK(unchunked(peer.reply) == "one" + lab.world.h.big);
  CHECK(lab.storage_back());
}

TEST_CASE("http sources: finish() waits for no buffer once a declared length is met") {
  writing_lab lab;
  lab.world.h.between = [&] { lab.responses.exhaust(); };
  session& peer = lab.get("/length");
  REQUIRE(lab.ends(peer));
  CHECK_EQ(lab.ended_after(peer), 0);
  CHECK(peer.reply.ends_with("\r\n\r\nwhole"));
  REQUIRE(lab.world.h.results.size() == 3);
  CHECK(lab.world.h.results[2]);
}

TEST_CASE("http sources: finish() reports a declared length that was not met") {
  writing_lab lab;
  session& peer = lab.get("/short");
  REQUIRE(lab.ends(peer));
  REQUIRE(lab.world.h.results.size() == 3);
  CHECK(!lab.world.h.results[2]);
}

TEST_CASE("http sources: finish() gives a buffer too small for its trailers back before a wait") {
  writing_lab lab; // one buffer: held on to, the wait would be for itself
  session& peer = lab.get("/trailers");
  REQUIRE(lab.ends(peer));
  CHECK_EQ(lab.ended_after(peer), 0);
  CHECK_EQ(count(peer.reply, "\r\nD: "), 1u);
  CHECK(peer.reply.ends_with("v\r\n\r\n"));
}

TEST_CASE("http sources: the 500 for a streaming handler that threw waits for its buffer") {
  writing_lab lab;
  lab.world.h.between = [&] { lab.responses.exhaust(); };
  session& peer = lab.get("/throw");
  lab.pass(seconds(10));
  CHECK(!peer.ended);
  lab.responses.recover();
  REQUIRE(lab.ends(peer));
  CHECK(peer.reply.starts_with("HTTP/1.1 500 Internal Server Error\r\n"));
  CHECK_EQ(lab.world.stats.handler_failures, 1u);
  CHECK(lab.storage_back());
}

TEST_CASE("http sources: a source that fails under a streaming write ends the connection") {
  writing_lab lab;
  lab.response_source.failure = trouble::out_of_space;
  session& peer = lab.get("/big");
  REQUIRE(lab.ends(peer));
  CHECK_EQ(lab.ended_after(peer), 0);
  CHECK(peer.reply.empty());
  CHECK_EQ(lab.world.stats.no_buffer, 1u);
  lab.response_source.failure = trouble::none;
  session& next = lab.get("/big");
  REQUIRE(lab.ends(next));
  CHECK(unchunked(next.reply) == lab.world.h.big);
  CHECK(lab.storage_back());
}

TEST_CASE("http sources: a request after a slow streamed response starts afresh") {
  writing_lab lab;
  lab.response_source.delay = seconds(20);
  session& peer = lab.get("/two", "");
  lab.pass(seconds(45));
  CHECK(!peer.ended);
  lab.say(peer, "BAD\r\n\r\n"); // its answer is not part of the last write
  lab.pass(seconds(1));
  CHECK_EQ(count(peer.reply, "HTTP/1.1 400 Bad Request\r\n"), 1u);
}
