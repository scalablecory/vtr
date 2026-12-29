// Kept connections over TLS, with tls::over on this end and tls::testing::secure_peer on the
// other: a question is answered, the connection is used again, and the server hears a goodbye
// whichever way it ends.
#include <array>
#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vtr/coro/when_all.hpp>
#include <vtr/dns/kept_connections.hpp>
#include <vtr/dns/testing/server.hpp>
#include <vtr/net/run.hpp>
#include <vtr/net/testing/made_up_network.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/tls/connect.hpp>
#include <vtr/tls/testing/secure_peer.hpp>
#include <vtr/tls/testing/test_credentials.hpp>

using namespace vtr;
using net::testing::made_up_network;
using time::seconds;

namespace {

constexpr io::ipv4_address address = io::ipv4_address::from_octets(192, 0, 2, 7);

// Opens a connection and shakes hands.
struct opener {
  using endpoint_type = io::ipv6_endpoint;
  using stream_type = tls::secure_stream<net::testing::made_up_stream>;
  task<stream_type> operator()(const io::ipv6_endpoint& to) {
    auto below = co_await net->connect(to);
    co_return co_await tls::over(*net, std::move(*below), name, theirs->options());
  }
  random::generator& random() noexcept { return *numbers; }
  made_up_network* net;
  random::generator* numbers;
  tls::testing::test_credentials* theirs;
  std::string_view name;
};
using lines_type = dns::kept_connections<opener>;

// What the server saw.
struct served {
  unsigned connections = 0, refused = 0, answers = 0, goodbyes = 0;
  unsigned cut_off = 0; // after the handshake, without a goodbye
  unsigned answered_nobody = 0;
};

// Answers until the client says goodbye, or cuts it off.
task<void> answer_all(auto& peer, served& out) {
  bool speaking = false;
  try {
    while (true) {
      speaking = false;
      const std::string heard = co_await peer.hear();
      if (heard.empty()) {
        ++out.goodbyes;
        break;
      }
      const auto bytes = std::as_bytes(std::span(heard));
      REQUIRE(bytes.size() == 2u + load_be16(bytes.data()));
      dns::reader read(bytes.subspan(2));
      const auto header = read.read_header();
      dns::reader::question of;
      REQUIRE(header && read.read_question(of));
      std::array<std::byte, 600> room;
      dns::testing::server_script script;
      script.any_other = address;
      const std::size_t size =
          dns::testing::build_reply(script, header->id, of, std::span(room).subspan(2));
      store_be16(room.data(), static_cast<std::uint16_t>(size));
      speaking = true;
      co_await peer.say({reinterpret_cast<const char*>(room.data()), 2 + size});
      ++out.answers;
    }
  } catch (const vtr::failure&) {
    // Its answer may meet a client that has said goodbye and gone.
    ++(speaking ? out.answered_nobody : out.cut_off);
  }
}
// One connection after the other.
task<void> serve(made_up_network& net, tls::testing::test_credentials& theirs,
                 io::cancel_token stop, served& out) {
  auto door = net.listen({io::ipv6_address::loopback(), 853});
  while (true) {
    auto below = co_await door.accept(stop);
    if (!below)
      break;
    ++out.connections;
    tls::testing::secure_peer peer(net, std::move(*below), theirs.who());
    const bool secure = co_await peer.greet();
    out.refused += peer.refused();
    if (secure)
      co_await answer_all(peer, out);
    co_await peer.quiet();
  }
}

// One question, waited for as long as `most`. Whether it has the right answer.
task<bool> ask(made_up_network& net, lines_type& lines, time::duration most = seconds(5)) {
  dns::name host;
  REQUIRE(host.assign("www.example"));
  lines_type::question one(lines, {io::ipv6_address::loopback(), 853}, host, dns::type_a);
  io::cancel_source over;
  const lines_type::question::waiting here(one, over);
  if (!one.is_over())
    co_await io::pause_until(net.loop(), net.loop().now() + most, over.token());
  const dns::response* const said = one.answer();
  co_return said != nullptr && said->count == 1;
}

// The network, the server and what it saw.
struct world {
  made_up_network net;
  tls::testing::test_credentials theirs;
  random::generator numbers{{3, 4}};
  served seen;
  opener to(std::string_view name) { return {&net, &numbers, &theirs, name}; }
  void run(task<void> client) {
    net::run(net, [&](auto&) { return both(*this, std::move(client)); });
  }
  static task<void> both(world& in, task<void> client) {
    io::cancel_source over;
    co_await when_all(serve(in.net, in.theirs, over.token(), in.seen),
                      then_stop(std::move(client), over));
  }
  static task<void> then_stop(task<void> client, io::cancel_source& over) {
    co_await std::move(client);
    over.request_cancel();
  }
};

task<void> three_ends(world& in) {
  const auto wait = [&in] { return in.net.loop().sleep_for(seconds(2)); };
  {
    lines_type lines(in.to("server.test"), in.net.loop());
    CHECK(co_await ask(in.net, lines));
    CHECK(co_await ask(in.net, lines));
    CHECK_EQ(in.seen.connections, 1u);
    co_await in.net.loop().sleep_for(seconds(12));
    CHECK_EQ(in.seen.goodbyes, 1u);
    CHECK(co_await ask(in.net, lines));
    lines.forget();
    co_await wait();
    CHECK_EQ(in.seen.goodbyes, 2u);
    CHECK(co_await ask(in.net, lines));
  }
  co_await wait();
  CHECK_EQ(in.seen.goodbyes, 3u);
}

task<void> wrong_name(world& in) {
  lines_type lines(in.to("other.test"), in.net.loop());
  const time::instant from = in.net.loop().now();
  const bool answered = co_await ask(in.net, lines);
  CHECK(!answered);
  CHECK(in.net.loop().now() - from < seconds(1));
  const dns::unreachable* const why = lines.trouble();
  REQUIRE(why != nullptr);
  CHECK(why->code == errc::authentication);
  CHECK(why->domain != nullptr);
  CHECK_EQ(why->detail, static_cast<std::uint16_t>(tls::connect_error::other_name));
}

task<void> goes_after(world& in, time::duration wait) {
  {
    lines_type lines(in.to("server.test"), in.net.loop());
    (void)co_await ask(in.net, lines, wait);
  }
  co_await in.net.loop().sleep_for(seconds(2));
}

} // namespace

TEST_CASE("dns kept secure: questions are answered over one TLS connection, which ends with a "
          "goodbye after 10 s, with forget() and with its owner") {
  world here;
  here.run(three_ends(here));
  CHECK_EQ(here.seen.connections, 3u);
  CHECK_EQ(here.seen.answers, 4u);
}

TEST_CASE("dns kept secure: a certificate for another name fails the question at once, says why, "
          "and nothing is asked") {
  world here;
  here.run(wrong_name(here));
  CHECK_EQ(here.seen.refused, 1u);
  CHECK_EQ(here.seen.answers, 0u);
}

TEST_CASE("dns kept secure: the owner may go at any moment of a handshake or a question") {
  unsigned before = 0, after = 0;
  for (unsigned at = 0; at <= 60; ++at) {
    world here;
    here.run(goes_after(here, time::microseconds(10 * at))); // the way there takes 50 us
    CHECK(here.seen.connections <= 1);
    CHECK_EQ(here.seen.cut_off, 0u);
    ++(here.seen.answers == 0 ? before : after);
  }
  CHECK(before >= 3);
  CHECK(after >= 3);
}
