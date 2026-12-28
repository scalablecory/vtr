// What a web::client sends: bodies that come in pieces from the program, and what a server says
// before it has all of a large one. Over http and https, on a made-up network, whose hours take
// no time.
#include "world.hpp"
#include <algorithm>
#include <charconv>
#include <cstring>
#include <optional>
#include <string>
#include <vtr/net/testing/made_up_network.hpp>
#include <vtr/testing/testing.hpp>

using namespace fixture;
using namespace vtr::literals;
using net::testing::made_up_network;

namespace {

using made_up_world = basic_world<made_up_network>;
using poster = made_up_world::test_client;

// The bytes that every source here gives: which one it is can be told from its place.
char at_place(std::size_t place) { return static_cast<char>('a' + (place * 7 + place / 251) % 26); }
std::string text_of(std::size_t size) {
  std::string all(size, '\0');
  for (std::size_t place = 0; place != size; ++place)
    all[place] = at_place(place);
  return all;
}

// Gives `size` bytes, `most` at a time. The others below give it other faces.
struct plain_source {
  std::size_t total = 0;
  std::size_t most = 100'000;
  std::size_t given = 0;
  int ends = 0; // how often it said that there is no more
  std::size_t read(std::span<std::byte> room) {
    CHECK(!room.empty());
    const std::size_t count = std::min({room.size(), most, total - given});
    for (std::size_t each = 0; each != count; ++each)
      room[each] = static_cast<std::byte>(at_place(given + each));
    given += count;
    ends += count == 0 ? 1 : 0;
    return count;
  }
};
struct sized_source : plain_source {
  std::optional<std::uint64_t> says;
  std::optional<std::uint64_t> size() const { return says ? *says : total; }
};
struct source_again : sized_source {
  bool rewind() {
    given = 0;
    return true;
  }
};
// Takes its time for each piece, and stops when it is told to.
struct slow_source : plain_source {
  exec::executor* loop = nullptr;
  time::duration each = {};
  task<std::size_t> read(std::span<std::byte> room, io::cancel_token stop) {
    const auto slept = co_await loop->sleep_for(each, stop);
    co_return slept.has_value() ? plain_source::read(room) : 0;
  }
};
// Has one piece, and nothing more for two hours. It says that it was stopped, or throws.
struct stuck_source : plain_source {
  exec::executor* loop = nullptr;
  bool throws = false;
  task<std::size_t> read(std::span<std::byte> room, io::cancel_token stop) {
    if (given != 0) {
      const auto slept = co_await loop->sleep_for(time::minutes(120), stop);
      if (!slept && throws)
        raise<state_conflict>(errc::canceled);
      if (!slept)
        co_return 0;
    }
    co_return plain_source::read(room);
  }
};
// Has nothing, and is not changed by being asked.
struct const_source {
  std::size_t read(std::span<std::byte>) const { return 0; }
};
struct later_source : plain_source {
  task<std::size_t> read(std::span<std::byte> room) { co_return plain_source::read(room); }
};

static_assert(web::piece_source<plain_source>);
static_assert(web::piece_source<later_source>);
static_assert(web::piece_source<slow_source>);
static_assert(!web::piece_source<std::string>);

// The body of a request as its head frames it.
std::string body_of(const std::string& request) {
  const std::size_t end = request.find("\r\n\r\n") + 4;
  if (request.find("Transfer-Encoding: chunked") > end)
    return request.substr(end);
  std::string all;
  for (std::size_t at = end;;) {
    std::size_t size = 0;
    const char* const from = request.data() + at;
    const auto read = std::from_chars(from, request.data() + request.size(), size, 16);
    CHECK(read.ptr != from);
    if (size == 0)
      return all;
    at = request.find("\r\n", at) + 2;
    all += request.substr(at, size);
    CHECK_EQ(request.substr(at + size, 2), "\r\n");
    at += size + 2;
  }
}

// A program that posts something and then asks for "/next".
struct sender : made_up_world {
  bool secure = false;
  std::string path = "/";
  std::function<task<web::answer>(sender&, poster&, const std::string&)> posts;
  std::string next; // the answer to the second request
  time::duration took = {};

  static task<std::string> go(made_up_world& on, poster& web) {
    auto& self = static_cast<sender&>(on);
    self.next.clear();
    const auto began = on.net->loop().now();
    std::string end;
    try {
      auto page = co_await self.posts(self, web, self.to(self.path));
      self.took = on.net->loop().now() - began;
      end = page.reason();
      end += ": ";
      end += co_await page.text();
    } catch (const vtr::failure& e) {
      self.took = on.net->loop().now() - began;
      end = told(e);
    }
    on.impatient_after = 0;
    const auto theirs = std::exchange(on.answer, [](const std::string&) { return ok("next"); });
    auto page = co_await web.get(self.to("/next"));
    self.next = co_await page.text();
    on.answer = theirs;
    co_return end;
  }
  std::string to(std::string_view where) const { return secure ? secure_at(where) : at(where); }
  // Posts from `source` and gives what came of it.
  template <class Source>
  std::string post(Source& source, web::request_options with = {}) {
    options = with;
    posts = [&source](sender& self, poster& web, const std::string& where) {
      return web.post(where, source, self.options);
    };
    return run(go);
  }
  std::string post_text(const std::string& text) {
    posts = [&text](sender&, poster& web, const std::string& where) {
      return web.post(where, text);
    };
    return run(go);
  }
  // The latest request but the last one, for "/next".
  const std::string& sent() const {
    REQUIRE(heard.size() >= 2);
    return heard[heard.size() - 2];
  }
};

void both_ways(void (*one)(sender&)) {
  for (const bool secure : {false, true}) {
    sender s;
    s.secure = secure;
    one(s);
  }
}

constexpr std::string_view nobody_knows =
    "connection_failure: there is no answer, and it may have done what was asked, or not: look "
    "there before you send it again";
constexpr std::string_view no_room =
    "HTTP/1.1 413 Content Too Large\r\nContent-Length: 9\r\n\r\ntoo large";

} // namespace

TEST_CASE("web client body: one that has a size is told first and sent as it is") {
  both_ways([](sender& s) {
    for (const std::size_t size : {1, 8'000, 16'384, 100'000}) {
      sized_source from;
      from.total = size;
      CHECK_EQ(s.post(from), "200 OK: hello");
      CHECK(s.sent().contains("\r\nContent-Length: " + std::to_string(size) + "\r\n"));
      CHECK(!s.sent().contains("Transfer-Encoding"));
      CHECK(body_of(s.sent()) == text_of(size));
      CHECK_EQ(from.ends, 0); // the size says it
      CHECK_EQ(s.next, "next");
    }
  });
}

TEST_CASE("web client body: one without a size goes out in chunks, whatever its pieces") {
  both_ways([](sender& s) {
    for (const std::size_t most : {1, 1'000, 100'000}) {
      plain_source from{.total = most == 1 ? 40u : 50'000u, .most = most};
      CHECK_EQ(s.post(from), "200 OK: hello");
      CHECK(s.sent().contains("\r\nTransfer-Encoding: chunked\r\n"));
      CHECK(!s.sent().contains("Content-Length"));
      CHECK(body_of(s.sent()) == text_of(from.total));
      CHECK_EQ(from.ends, 1);
      CHECK_EQ(s.connections, 1);
    }
  });
}

TEST_CASE("web client body: an empty one says so") {
  both_ways([](sender& s) {
    plain_source nothing;
    CHECK_EQ(s.post(nothing), "200 OK: hello");
    CHECK(s.sent().contains("\r\nContent-Length: 0\r\n"));
    sized_source none;
    CHECK_EQ(s.post(none), "200 OK: hello");
    CHECK(s.sent().contains("\r\nContent-Length: 0\r\n"));
    CHECK_EQ(none.ends, 0);
  });
}

TEST_CASE("web client body: a read may be a task, and may know when to stop") {
  both_ways([](sender& s) {
    later_source later;
    later.total = 40'000;
    CHECK_EQ(s.post(later), "200 OK: hello");
    CHECK(body_of(s.sent()) == text_of(40'000));
    slow_source slow;
    slow.total = 40'000;
    s.posts = [&slow](sender& on, poster& web, const std::string& where) {
      slow.loop = &on.net->loop();
      return web.post(where, slow);
    };
    CHECK_EQ(s.run(sender::go), "200 OK: hello");
    CHECK(body_of(s.sent()) == text_of(40'000));
  });
}

TEST_CASE("web client body: one that is shorter than it said is a failure, more is left out") {
  both_ways([](sender& s) {
    sized_source from;
    from.total = 30'000;
    from.says = 30'001;
    CHECK_EQ(s.post(from), "io_failure: what was to be sent ended before the size that it had at "
                           "first, so the server did not get it whole");
    CHECK_EQ(s.heard.size(), std::size_t{1}); // "/next" alone was whole
    CHECK_EQ(s.connections, 2);
    sized_source more;
    more.total = 30'000;
    more.says = 20'000;
    CHECK_EQ(s.post(more), "200 OK: hello");
    CHECK(body_of(s.sent()) == text_of(20'000));
    CHECK_EQ(s.connections, 1);
  });
}

TEST_CASE("web client body: what its read throws ends the request and passes through") {
  both_ways([](sender& s) {
    struct failing : plain_source {
      std::size_t read(std::span<std::byte> room) {
        if (given == 0)
          return plain_source::read(room);
        // As one that reads the answer of another server does.
        raise<connection_failure>(web::error::cut_off);
      }
    } from;
    from.total = 20'000;
    CHECK_EQ(s.post(from), "connection_failure: it hung up before its answer was whole");
    CHECK_EQ(s.heard.size(), std::size_t{1});
    CHECK_EQ(s.connections, 2);
    // A full disk of its own is not the client's memory.
    struct full {
      static std::size_t read(std::span<std::byte>) { raise<out_of_space>(errc::no_space); }
    } disk;
    CHECK_EQ(s.post(disk), told(out_of_space(errc::no_space)));
    // Also when an answer with a short body, a redirect, came just before.
    struct once_only {
      int rounds = 0;
      std::size_t read(std::span<std::byte> room) {
        if (rounds == 2)
          raise<state_conflict>(errc::closed);
        room[0] = std::byte{'x'};
        return 1;
      }
      static std::optional<std::uint64_t> size() { return 1; }
      bool rewind() {
        ++rounds;
        return true;
      }
    } second;
    s.answer = [](const std::string&) { return moved(307, "/second"); };
    CHECK_EQ(s.post(second), "state_conflict: closed");
    CHECK_EQ(s.next, "next");
    CHECK_EQ(s.heard.size(), std::size_t{2});
  });
}

TEST_CASE("web client body: a redirect that wants it again gets it, or is the answer") {
  both_ways([](sender& s) {
    const auto to_second = [](int status) {
      return [status](const std::string& request) {
        return first_line(request).contains(" / ") ? moved(status, "/second") : ok("hello");
      };
    };
    for (const int status : {307, 308}) {
      s.answer = to_second(status);
      source_again again;
      again.total = 40'000;
      CHECK_EQ(s.post(again), "200 OK: hello");
      REQUIRE(s.heard.size() == 3);
      CHECK(first_line(s.heard[1]) == "POST /second HTTP/1.1");
      CHECK(body_of(s.heard[0]) == text_of(40'000));
      CHECK(body_of(s.heard[1]) == text_of(40'000));
      s.answer = to_second(status);
      plain_source once{.total = 40'000};
      CHECK_EQ(s.post(once), std::to_string(status) + " Moved: moved");
      CHECK_EQ(s.heard.size(), std::size_t{2});
    }
    s.answer = to_second(303); // which wants none
    plain_source once{.total = 40'000};
    CHECK_EQ(s.post(once), "200 OK: hello");
    REQUIRE(s.heard.size() == 3);
    CHECK(first_line(s.heard[1]) == "GET /second HTTP/1.1");
    CHECK_EQ(body_of(s.heard[1]), "");
  });
}

TEST_CASE("web client body: one that takes longer than `within` is no failure") {
  both_ways([](sender& s) {
    slow_source slow;
    slow.total = 100;
    slow.most = 10;
    slow.each = 5_s;
    s.options = {.within = 2_s, .silence = 1_s};
    s.posts = [&slow](sender& on, poster& web, const std::string& where) {
      slow.loop = &on.net->loop();
      return web.post(where, slow, on.options);
    };
    CHECK_EQ(s.run(sender::go), "200 OK: hello");
    CHECK(body_of(s.sent()) == text_of(100));
    CHECK(s.took >= 50_s);
    // The answer has that long, counted from the end of the body.
    s.answer = [](const std::string&) { return reply{"", then::sleeps}; };
    slow.given = 0;
    CHECK_EQ(s.run(sender::go), "connection_failure: it took too long");
    CHECK(s.took >= 57_s);
    CHECK(s.took < 58_s);
  });
}

TEST_CASE("web client body: a server that takes no more of it is given up after `silence`") {
  both_ways([](sender& s) {
    // It says nothing, and hears nothing from the first bytes on.
    s.impatient_after = 100;
    s.answer = [](const std::string&) { return reply{"", then::sleeps}; };
    plain_source endless{.total = std::size_t{1} << 40};
    CHECK_EQ(s.post(endless, {.within = 30_s, .silence = 3_s}),
             "connection_failure: it took too long");
    CHECK(s.took >= 3_s);
    CHECK(s.took < 4_s);
    CHECK(endless.given < 3'000'000); // what it could not send it did not ask for
    CHECK_EQ(s.next, "next");
  });
}

TEST_CASE("web client body: nobody there is known within `within`, before anything is asked for") {
  sender s;
  s.secure = true;
  s.secure_door_sleeps = true;
  plain_source from{.total = 10};
  s.posts = [&from](sender&, poster& web, const std::string& where) {
    return web.post(where, from, {.within = 2_s});
  };
  const std::string end = s.run([](made_up_world& on, poster& web) -> task<std::string> {
    auto& self = static_cast<sender&>(on);
    const auto began = on.net->loop().now();
    std::string said;
    try {
      auto page = co_await self.posts(self, web, self.to("/"));
      said = page.reason();
    } catch (const vtr::failure& e) {
      said = told(e);
    }
    self.took = on.net->loop().now() - began;
    co_return said;
  });
  CHECK_EQ(end, "connection_failure: it took too long");
  CHECK(s.took >= 2_s);
  CHECK(s.took < 3_s);
  CHECK_EQ(from.given, std::size_t{0});
}

TEST_CASE("web client body: a program that stops while its body waits is stopped at once") {
  both_ways([](sender& s) {
    const std::string end = s.run([](made_up_world& on, poster& web) -> task<std::string> {
      auto& self = static_cast<sender&>(on);
      slow_source slow;
      slow.total = 100;
      slow.most = 10;
      slow.each = 10_s;
      slow.loop = &on.net->loop();
      const auto began = slow.loop->now();
      const std::string where = self.to("/");
      const auto page = co_await io::within(
          *slow.loop, 25_s, [&](io::cancel_token stop) { return web.post(where, slow, {}, stop); });
      CHECK(!page);
      CHECK(slow.loop->now() - began < 26_s);
      CHECK_EQ(slow.given, std::size_t{20});
      co_return "stopped";
    });
    CHECK_EQ(end, "stopped");
    CHECK(s.heard.empty()); // it did not look like a whole one
  });
}

TEST_CASE("web client body: a no that comes before the end is the answer, and ends the sending") {
  both_ways([](sender& s) {
    for (const then after : {then::listens, then::sleeps, then::hangs_up}) {
      const auto says_no = [&s, after](std::string before) {
        s.impatient_after = 1'000;
        s.answer = [&s, after, before](const std::string&) {
          s.impatient_after = 0;
          return reply{before + std::string(no_room), after};
        };
      };
      says_no("");
      plain_source long_one{.total = 30'000'000};
      CHECK_EQ(s.post(long_one), "413 Content Too Large: too large");
      CHECK(long_one.given < 5'000'000);
      CHECK(s.took < 1_s);
      CHECK_EQ(s.connections, 2); // half a request is on the first
      CHECK_EQ(s.next, "next");

      says_no("HTTP/1.1 103 Early Hints\r\nLink: </a>\r\n\r\n");
      const std::string text = text_of(20'000'000);
      CHECK_EQ(s.post_text(text), "413 Content Too Large: too large");
      CHECK(s.took < 1_s);
      CHECK_EQ(s.connections, 2);
    }
  });
}

TEST_CASE("web client body: a server that said no gets a part of the request and not a byte more") {
  both_ways([](sender& s) {
    const std::string text = text_of(20'000'000);
    for (const bool in_pieces : {false, true}) {
      s.impatient_after = 1'000;
      s.answer = [&s](const std::string&) {
        s.impatient_after = 0;
        return reply{std::string(no_room)}; // and it goes on listening
      };
      sized_source pieces{{.total = text.size()}, {}};
      CHECK_EQ(in_pieces ? s.post(pieces) : s.post_text(text), "413 Content Too Large: too large");
      REQUIRE(s.came.size() == 2);
      const std::string_view got = s.came[0];
      const std::size_t head = got.find("\r\n\r\n") + 4;
      REQUIRE(head > 4 && head < got.size());
      CHECK(got.starts_with("POST / HTTP/1.1\r\n"));
      CHECK(got.size() < text.size());
      CHECK(text.starts_with(got.substr(head)));
    }
  });
}

TEST_CASE("web client body: a redirect from a server that does not take the rest gets it whole") {
  both_ways([](sender& s) {
    const std::string text = text_of(3'000'000);
    for (const bool in_pieces : {false, true}) {
      s.impatient_after = 1'000;
      s.answer = [&s](const std::string&) {
        if (std::exchange(s.impatient_after, 0) != 0)
          return reply{moved(307, "/second").bytes, then::hangs_up};
        return ok("hello");
      };
      source_again pieces;
      pieces.total = text.size();
      CHECK_EQ(in_pieces ? s.post(pieces) : s.post_text(text), "200 OK: hello");
      REQUIRE(s.heard.size() == 3);
      CHECK(s.heard[0].size() < text.size());
      CHECK_EQ(first_line(s.heard[1]), "POST /second HTTP/1.1");
      CHECK(body_of(s.heard[1]) == text);
    }
  });
}

// What the next read of `from` gives, with room for so much.
static task<std::string> read_of(auto& from, std::size_t room) {
  std::string out(room, '\0');
  const auto got = co_await from.read(vtr::lease::borrow(std::as_writable_bytes(std::span(out))));
  out.resize(got.status.value_or(0));
  co_return out;
}

TEST_CASE("web client body: an early answer is read in pieces, and by nobody else") {
  made_up_network net;
  net::run(net, [](auto& on) -> task<void> {
    using wire_type = web::detail::wire<made_up_network::stream_type, false>;
    auto door = on.listen({loopback, 0});
    const auto there = door.local_endpoint();
    paged_buffer_pool<> buffers(4096);
    const auto hears = [&buffers](wire_type& wire, std::string_view text) {
      vtr::lease early = buffers.try_acquire();
      std::memcpy(early.append(text.size()).data(), text.data(), text.size());
      wire.hear_first(std::move(early));
    };
    wire_type wire;
    std::string got;

    auto first = co_await on.connect(there);
    auto its_end = co_await door.accept({});
    REQUIRE(first && its_end);
    wire.open(wire_type::line_type(std::move(*first)));
    plain_peer<made_up_network::stream_type> peer{std::move(*its_end)};
    hears(wire, "early answer");
    co_await peer.say(" and the rest");
    for (const std::string_view piece : {"early", " answ", "er"}) {
      CHECK_EQ(buffers.in_use(), 1u);
      got = co_await read_of(wire, 5);
      CHECK_EQ(got, piece);
    }
    CHECK_EQ(buffers.in_use(), 0u);
    got = co_await read_of(wire, 64);
    CHECK_EQ(got, " and the rest");

    hears(wire, "of the first");
    wire.close();
    CHECK_EQ(buffers.in_use(), 0u); // its memory does not wait for the next connection

    auto second = co_await on.connect(there);
    auto other_end = co_await door.accept({});
    REQUIRE(second && other_end);
    hears(wire, "of nobody");
    wire.open(wire_type::line_type(std::move(*second)));
    peer.stream = std::move(*other_end);
    co_await peer.say("of the second");
    got = co_await read_of(wire, 64);
    CHECK_EQ(got, "of the second");
    wire.close();
  });
}

TEST_CASE("web client body: a yes that comes before the end does not end the sending") {
  both_ways([](sender& s) {
    s.impatient_after = 1'000;
    s.answer = [&s](const std::string&) {
      s.impatient_after = 0;
      return ok("early");
    };
    const std::string text = text_of(300'000);
    CHECK_EQ(s.post_text(text), "200 OK: early");
    CHECK_EQ(s.next, "next");
    CHECK_EQ(s.connections, 1);
    REQUIRE(s.heard.size() == 2);
    CHECK(s.heard[0].size() + s.heard[1].size() > text.size());
  });
}

TEST_CASE("web client body: a yes from a server that does not take the rest is none") {
  both_ways([](sender& s) {
    for (const then after : {then::sleeps, then::hangs_up, then::ends}) {
      for (const reply& yes : {ok("got it"), moved(303, "/done"), moved(302, "/done")}) {
        s.impatient_after = 1'000;
        s.answer = [&](const std::string&) {
          s.impatient_after = 0;
          return reply{yes.bytes, after};
        };
        plain_source endless{.total = std::size_t{1} << 40};
        CHECK_EQ(s.post(endless, {.silence = 3_s}), std::string(nobody_knows));
        CHECK(s.took < (after == then::sleeps ? 4_s : 1_s));
        CHECK_EQ(s.next, "next");
      }
    }
  });
}

TEST_CASE("web client body: one that waits is not waited for when the server has gone or says no") {
  both_ways([](sender& s) {
    const std::pair<std::string, std::string> cases[] = {
        {"", std::string(nobody_knows)},
        {std::string(no_room), "413 Content Too Large: too large"},
        {ok("got it").bytes, std::string(nobody_knows)},
        {moved(307, "/there").bytes, "307 Moved: moved"}};
    for (const bool throws : {false, true}) {
      for (const auto& [says, end] : cases) {
        s.impatient_after = 1;
        s.answer = [&](const std::string&) {
          s.impatient_after = 0;
          return reply{says, then::hangs_up};
        };
        stuck_source stuck;
        stuck.total = 100;
        stuck.most = 10;
        stuck.throws = throws;
        s.posts = [&stuck](sender& self, poster& web, const std::string& where) {
          stuck.loop = &self.net->loop();
          return web.post(where, stuck);
        };
        CHECK_EQ(s.run(sender::go), end);
        CHECK(s.took < 1_s);
        CHECK_EQ(stuck.given, std::size_t{10});
      }
    }
  });
}

TEST_CASE("web client body: what follows a redirect has a limit, though the body had none") {
  both_ways([](sender& s) {
    const std::string slow_words = "HTTP/1.1 303 See Other\r\nContent-Length: 16000\r\nLocation: ";
    s.answer = [&](const std::string& request) {
      return first_line(request).contains(" / ")
                 ? reply{slow_words + "/second\r\n\r\n", then::drips}
                 : ok("hello");
    };
    plain_source some{.total = 100};
    CHECK_EQ(s.post(some, {.within = 2_s, .silence = 2_s}), "200 OK: hello");
    CHECK(s.took >= 2_s);
    CHECK(s.took < 3_s);

    if (s.secure) // from there it goes to no http
      return;
    s.answer = [&s](const std::string&) { return moved(303, s.at("/", "hanging.example")); };
    plain_source more{.total = 100};
    CHECK_EQ(s.post(more, {.within = 2_s}), "connection_failure: it took too long");
    CHECK(s.took >= 2_s);
    CHECK(s.took < 3_s);
  });
}

TEST_CASE("web client body: one that is posted again begins anew, and a const one is one") {
  both_ways([](sender& s) {
    source_again again;
    again.total = 40'000;
    for (int times = 0; times != 2; ++times) {
      CHECK_EQ(s.post(again), "200 OK: hello");
      CHECK(body_of(s.sent()) == text_of(40'000));
    }
    const const_source none;
    CHECK_EQ(s.post(none), "200 OK: hello");
    CHECK_EQ(body_of(s.sent()), "");
  });
}

TEST_CASE("web client body: a server that hangs up without a word may have done it") {
  both_ways([](sender& s) {
    for (const then after : {then::hangs_up, then::ends}) { // `ends`: while a write waits
      s.impatient_after = 1'000;
      s.answer = [after](const std::string&) { return reply{"", after}; };
      plain_source endless{.total = std::size_t{1} << 40};
      CHECK_EQ(s.post(endless), std::string(nobody_knows));
      CHECK(s.took < 1_s);
      CHECK_EQ(s.next, "next");
    }
  });
}
