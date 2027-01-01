// What of an answer arrives when the HTTP/1.1 server stops before all of it is on the wire, over
// the TCP of a net::machine and over TLS on it: the client reads nothing for a while, so the
// answer's end still waits in TCP or in TLS when the handler has returned; and the client may have
// asked again meanwhile, which nobody reads any more. (http_stop_test has every kind of handler,
// over pipes that take each write at once.) And what the system may still write when a secure
// connection has gone.
#include "two_machines.hpp"

#include <algorithm>
#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vtr/allocators/pages.hpp>
#include <vtr/http/server.hpp>
#include <vtr/io/legacy.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/io/testing/keeping_stream.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/tls/connect.hpp>
#include <vtr/web/https.hpp>

using namespace vtr;
using two_machines::pair;

namespace {

struct one_day { // a net::machine does not know the date
  [[nodiscard]] std::uint64_t unix_ms() const noexcept { return 1'798'675'200'000; }
};

struct world : pair {
  one_day today;
  std::string fingerprint; // of the server's certificate
  io::cancel_source ends;  // the server's stop, which the client asks for
  bool served = false;
};

struct says_bye {
  world* on;
  std::size_t before; // bytes of text before the stop
  bool waits;         // for the stop, and says a last word then
  bool returned = false;
  task<void> stream(const http::request_head&, auto&, auto& out) {
    const std::string text(before, '#');
    (void)co_await out.write(std::string_view(text), io::write);
    if (waits) {
      (void)co_await on->server.loop().sleep_for(time::seconds(600), out.stop());
      CHECK(co_await out.write(std::string_view("bye"), io::write));
    }
    returned = true;
  }
};

task<void> serves(world& on, says_bye& says, bool secure) {
  paged_buffer_pool<> requests(16384), answers(16384);
  http::server_config config;
  http::server_stats stats;
  exec::executor& loop = on.server.loop();
  const web::https<> option{};
  web::detail::secure_end<web::kept_nowhere> end(option);
  static constexpr std::string_view names[] = {"10.0.0.50"};
  co_await end.begin(on.server, names, [&on](std::string_view line) {
    constexpr std::string_view before = "SHA-256 ";
    if (const auto found = line.find(before); found != std::string_view::npos)
      on.fingerprint = line.substr(found + before.size(), 95);
  });
  auto listener = on.server.listen({io::ipv6_address::any(), 443});
  auto made = co_await listener.accept(on.stop.token());
  REQUIRE(made.has_value());
  if (secure) {
    const auto line = end.open(std::move(*made));
    auto& state = line->state();
    REQUIRE(co_await state.handshake(on.stop.token()));
    co_await http::serve_connection(io::legacy_stream(state.handle()), loop, requests, answers,
                                    says, config, stats, on.ends.token());
    state.close();
    co_await state.quiesce();
  } else {
    co_await http::serve_connection(io::legacy_stream(std::move(*made)), loop, requests, answers,
                                    says, config, stats, on.ends.token());
  }
  on.served = true;
}

struct asked {
  std::size_t times = 1;                         // all before the stop, a second apart
  time::duration reads_after = time::seconds(5); // the stop: past the connection's linger
};

task<void> reads_late(world& on, auto& way, asked how, std::string& got) {
  paged_buffer_pool<> buffers(2048);
  constexpr std::string_view text = "GET / HTTP/1.1\r\nHost: x\r\n\r\n";
  for (std::size_t i = 0; i < how.times; ++i) {
    lease some = buffers.try_acquire();
    std::ranges::copy(std::as_bytes(std::span(text)), some.append(text.size()).begin());
    (void)co_await io::write_all(way, std::move(some), {}, io::flush);
    (void)co_await on.client.loop().sleep_for(time::seconds(1));
  }
  on.ends.request_cancel();
  (void)co_await on.client.loop().sleep_for(how.reads_after);
  try {
    while (true) {
      const auto some = co_await way.read(buffers.try_acquire());
      if (some.status.value_or(0) == 0)
        break;
      const auto piece = some.buffer.bytes();
      got.append(reinterpret_cast<const char*>(piece.data()), piece.size());
    }
  } catch (const vtr::failure& gone) {
    got += "(reset)";
  }
}

task<void> asks(world& on, bool secure, asked how, std::string& got) {
  auto way = co_await on.client.connect({on.server_address(), 443});
  REQUIRE(way.has_value());
  if (secure) {
    auto over =
        co_await tls::over(on.client, std::move(*way), "10.0.0.50",
                           {.exactly = std::string_view(on.fingerprint), .clock = on.today});
    co_await reads_late(on, over, how, got);
  } else {
    co_await reads_late(on, *way, how, got);
  }
  while (!on.served)
    (void)co_await on.client.loop().sleep_for(time::milliseconds(100));
}

// A text that a handler can write while its client reads nothing, and which then isn't all there.
constexpr std::size_t stuck = 60'000;

// All of an answer of `before` bytes, and `last` behind them, in chunks with their end.
void arrives(bool secure, std::size_t before, bool waits, asked how) {
  world here;
  says_bye says{&here, before, waits};
  std::string got;
  here.run(serves(here, says, secure), asks(here, secure, how, got));
  CHECK(says.returned);
  CHECK_EQ(static_cast<std::size_t>(std::ranges::count(got, '#')), before);
  CHECK_EQ(got.find("bye\r\n") != std::string::npos, waits);
  CHECK(got.ends_with("\r\n0\r\n\r\n"));
}

task<void> gives_a_handshake_up(world& on, io::testing::keeping_wire& wire) {
  const web::https<> option{};
  web::detail::secure_end<web::kept_nowhere> end(option);
  static constexpr std::string_view names[] = {"10.0.0.50"};
  co_await end.begin(on.server, names, [](std::string_view) {});
  {
    const auto line = end.open(io::testing::keeping_stream(wire));
    const auto shakes = [](auto& state) -> task<void> { (void)co_await state.handshake(); };
    const auto shaking = shakes(line->state());
    shaking.handle().resume();
    REQUIRE(wire.reading);
  }
  on.served = true;
}
task<void> waits_for_it(world& on) {
  while (!on.served)
    (void)co_await on.client.loop().sleep_for(time::milliseconds(100));
}

} // namespace

TEST_CASE("web server last word: a secure connection that goes while the system reads for it "
          "leaves the read its memory") {
  world here;
  io::testing::keeping_wire wire;
  here.run(gives_a_handshake_up(here, wire), waits_for_it(here));
  REQUIRE(!wire.kept.empty());
  const std::span<std::byte> room = wire.kept.spare();
  std::ranges::fill(room, std::byte{0xee}); // on linux-asan: it is memory still
  // And nobody else's.
  constexpr std::size_t size = 65536;
  void* const other = alloc::pages::allocate(size);
  const auto* const from = static_cast<const std::byte*>(other);
  CHECK((room.data() < from || room.data() >= from + size));
  alloc::pages::deallocate(other, size);
}

TEST_CASE("web server last word: over TLS it arrives with the answer's end, behind text that the "
          "client has not read yet") {
  arrives(true, stuck, true, {});
}

TEST_CASE("web server last word: over TLS the end arrives of an answer that the handler ended just "
          "before the stop") {
  // At some the last send is over, and TLS still has a part of it; at the longest it isn't over.
  for (std::size_t n = 30'000; n <= stuck; n += 2000)
    arrives(true, n, false, {});
}

TEST_CASE("web server last word: over TCP it arrives though the client has asked again") {
  for (std::size_t n = stuck; n <= 180'000; n += 20'000) // at some the client's window is full
    arrives(false, n, true, {.times = 2});
}

TEST_CASE("web server last word: over TLS it arrives though the client has asked again") {
  arrives(true, stuck, true, {.times = 2});
}
