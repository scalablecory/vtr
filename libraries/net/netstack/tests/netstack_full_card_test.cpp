// What a UDP socket and a ping say when the network card has no place for a frame: no_buffer_space,
// and never that something was sent which the card refused. Two machines that know each other, and
// a card with so many places in front of the first one's.
#include <vtr/net/testing/full_card.hpp>
#include <vtr/net/testing/sim_network.hpp>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <utility>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/io/error.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::time;
using net::testing::addr;
using net::testing::full_card;

namespace {
using network = net::testing::basic_sim_network<net::testing::with_ipv6>;

template <class Socket>
task<void> count_arrivals(Socket& at, buffer_pool& pool, std::vector<std::size_t>& sizes) {
  try {
    for (;;) {
      auto got = co_await at.receive_from(pool.try_acquire());
      if (got.status)
        sizes.push_back(got.status->size);
    }
  } catch (const state_conflict&) { // the socket is closed: the test's end
  }
}

struct pair {
  fixed_buffer_pool<32768, 4> pool; // before the network: a datagram of which parts are lost waits
  network lan;
  network::host_type& ours;
  network::host_type& theirs;
  std::vector<std::size_t> arrived;
  net::udp6_socket from, to;

  explicit pair(const tcp::config& connections = {})
      : ours((lan.tcp_config = connections, lan.add_host(2))), theirs(lan.add_host(3)) {
    lan.run_until(
        [&] {
          return !ours.net.ipv6_link_local().is_any() && !theirs.net.ipv6_link_local().is_any();
        },
        seconds(5));
    from = ours.net.udp6_bind(5000);
    to = theirs.net.udp6_bind(6000);
    theirs.net.enable_reassembly(pool);
    lan.ex.spawn(count_arrivals(to, pool, arrived));
    (void)send(four(), 1); // each learns where the other is
    (void)send(six(), 1);
    later();
    arrived.clear();
  }
  ~pair() {
    to.close();
    later();
  }
  void later() {
    const instant until = lan.w.now() + milliseconds(20);
    lan.w.at(until, [] {});
    lan.run_until([&] { return lan.w.now() >= until; }, seconds(1));
  }
  [[nodiscard]] static io::ipv6_endpoint four() {
    return io::ipv6_endpoint(io::ipv4_endpoint{addr(3), 6000});
  }
  [[nodiscard]] io::ipv6_endpoint six() const { return {theirs.net.ipv6_link_local(), 6000}; }
  lease filled(std::size_t size) {
    lease all = pool.try_acquire();
    std::memset(all.append(static_cast<std::uint32_t>(size)).data(), 0x5a, size);
    return all;
  }
  io::completion<std::size_t> send(io::ipv6_endpoint whom, std::size_t size) {
    return from.send_to(filled(size), whom).await_resume();
  }
};
// The answer "no", with the datagram given back as it was.
bool refused(const io::completion<std::size_t>& said, std::size_t size) {
  return !said.status && said.status.error() == io::error::no_buffer_space &&
         said.buffer.size() == size;
}
// What a ping says: error{} when it was answered.
task<void> ask_for(net::stack& from, io::ipv6_address whom, std::optional<io::error>& out,
                   io::cancel_token stop = {}) {
  const auto back = co_await from.ping(whom, 1, 1, {}, stop);
  out = back.status ? io::error{} : back.status.error();
}
} // namespace

TEST_CASE("netstack full card: a datagram that the card refuses is not called sent") {
  pair on;
  for (const io::ipv6_endpoint& whom : {pair::four(), on.six()}) {
    on.arrived.clear();
    full_card card(on.ours.net);
    CHECK(refused(on.send(whom, 100), 100));
    CHECK_EQ(card.refused, 1u);
    on.later();
    CHECK(on.arrived.empty());
    card.places = 1;
    const auto said = on.send(whom, 200);
    CHECK(said.status.has_value() && *said.status == 200);
    CHECK(refused(on.send(whom, 300), 300));
    on.later();
    CHECK(on.arrived == std::vector<std::size_t>{200});
  }
}

TEST_CASE("netstack full card: a ping that the card refuses ends at once") {
  pair on;
  for (const io::ipv6_address& whom : {on.six().address(), pair::four().address()}) {
    std::optional<io::error> said;
    io::cancel_source stop;
    {
      full_card card(on.ours.net);
      on.lan.ex.spawn(ask_for(on.ours.net, whom, said, stop.token()));
      on.later();
      CHECK(said == io::error::no_buffer_space);
      stop.request_cancel();
      on.later();
    }
    said.reset();
    on.lan.ex.spawn(ask_for(on.ours.net, whom, said));
    on.later();
    CHECK(said == io::error{});
  }
}

TEST_CASE("netstack full card: an IPv4 socket hears it too, to one, to all and to a group") {
  pair on;
  full_card card(on.ours.net);
  net::udp_socket from = on.ours.net.udp_bind(5001);
  for (const io::ipv4_address whom :
       {addr(3), io::ipv4_address::broadcast(), io::ipv4_address::from_octets(224, 0, 0, 251)}) {
    CHECK(refused(from.send_to(on.filled(100), {whom, 6000}).await_resume(), 100));
    CHECK(refused(from.send_from(on.filled(100), addr(2), {whom, 6000}).await_resume(), 100));
    card.places = 1;
    CHECK(from.send_to(on.filled(100), {whom, 6000}).await_resume().status.has_value());
  }
  // As a DHCP client sends before it has an address.
  const io::ipv4_endpoint all{io::ipv4_address::broadcast(), 67};
  CHECK(refused(from.send_from(on.filled(100), {}, all).await_resume(), 100));
}

TEST_CASE("netstack full card: a datagram in fragments goes whole, or none of it") {
  pair on;
  for (const io::ipv6_endpoint& whom : {pair::four(), on.six()}) {
    on.arrived.clear();
    full_card card(on.ours.net);
    card.places = 2;
    CHECK(refused(on.send(whom, 4000), 4000)); // three
    CHECK_EQ(card.taken + card.refused, 0u);
    card.places = 3;
    CHECK(on.send(whom, 4000).status.has_value());
    CHECK_EQ(card.taken, 3u);
    on.later();
    CHECK(on.arrived == std::vector<std::size_t>{4000});
    // A card that can't say beforehand: the datagram is lost, and the socket says so.
    card.tells_room = false;
    card.places = 2;
    CHECK(refused(on.send(whom, 4000), 4000));
    on.later();
    CHECK_EQ(on.arrived.size(), 1u);
  }
}

TEST_CASE("netstack full card: a socket says whether there is room before a datagram is made") {
  pair on;
  net::udp_socket from = on.ours.net.udp_bind(5001);
  CHECK(from.room_to_send() && on.from.room_to_send());
  {
    full_card card(on.ours.net);
    CHECK(!from.room_to_send() && !on.from.room_to_send());
    card.places = 1;
    CHECK(from.room_to_send() && on.from.room_to_send());
    card.places = 0;
    card.tells_room = false; // the send is refused
    CHECK(from.room_to_send());
    card.tells_room = true;
    from.close(); // and here it throws
    CHECK(from.room_to_send());
  }
  on.lan.seg.config().tx_queue = 0; // the host's own card
  CHECK(!on.from.room_to_send());
  on.lan.seg.config().tx_queue = 1;
  CHECK(on.from.room_to_send());
}

TEST_CASE("netstack full card: to an IPv4 neighbor that isn't known yet a datagram waits whole, or "
          "the socket says no") {
  pair on;
  full_card card(on.ours.net);
  card.places = 1000;
  const io::ipv6_endpoint nobody(io::ipv4_endpoint{addr(77), 6000});
  // Twenty-one fragments, and sixteen places to wait in: none goes, and the neighbor is asked for.
  CHECK(refused(on.send(nobody, 30000), 30000));
  CHECK_EQ(on.ours.net.stats().fragments_sent, 0u);
  CHECK_EQ(on.ours.net.stats().arp_pending_dropped, 0u);
  CHECK_EQ(card.taken, 1u); // the question
  const std::uint64_t asked = on.ours.net.stats().arp_requests;
  // To all and to a group there is nobody to ask for.
  for (const io::ipv4_address all :
       {io::ipv4_address::broadcast(), addr(255), io::ipv4_address::from_octets(224, 0, 0, 251)})
    CHECK(on.send(io::ipv6_endpoint(io::ipv4_endpoint{all, 6000}), 30000).status.has_value());
  CHECK_EQ(on.ours.net.stats().arp_requests, asked);
  for (std::size_t i = 0; i < 17; ++i) // the newest stay (RFC 1122 2.3.2.2)
    CHECK(on.send(nobody, 100).status.has_value());
  CHECK_EQ(on.ours.net.stats().arp_pending_dropped, 1u);
  // So many neighbors are being asked for that there is no place to remember another. That is not
  // the card's fault, and who holds all output back at a full card is not to do so here.
  pair next;
  std::size_t taken = 0, unreachable = 0;
  for (std::uint8_t i = 0; i < 16; ++i) {
    const auto said = next.send(io::ipv6_endpoint(io::ipv4_endpoint{addr(100 + i), 6000}), 100);
    taken += said.status.has_value() ? 1 : 0;
    unreachable += !said.status && said.status.error() == io::error::host_unreachable &&
                           said.buffer.size() == 100
                       ? 1
                       : 0;
  }
  CHECK_EQ(next.ours.net.stats().arp_pending_dropped, unreachable);
  CHECK_EQ(taken + unreachable, 16u);
  CHECK(unreachable > 0u);
  std::optional<io::error> ping;
  const io::ipv6_endpoint another(io::ipv4_endpoint{addr(99), 0});
  next.lan.ex.spawn(ask_for(next.ours.net, another.address(), ping));
  CHECK(next.lan.run_until([&] { return ping.has_value(); }, milliseconds(1)));
  CHECK(ping == io::error::host_unreachable);
  // Nor does a datagram push out another neighbor's only one.
  net::stack_limits few = net::testing::sim_limits(net::testing::with_ipv6);
  few.arp_pending = 2;
  network small(1, {}, few);
  auto socket = small.add_host(2).net.udp_bind(5000);
  for (std::uint8_t whom = 100; whom <= 102; ++whom) {
    lease some = on.filled(100);
    const auto said = socket.send_to(std::move(some), {addr(whom), 6000}).await_resume();
    if (whom != 102)
      CHECK(said.status.has_value());
    else
      CHECK(!said.status && said.status.error() == io::error::host_unreachable);
  }
  CHECK_EQ(small.hosts[0]->net.stats().arp_pending_dropped, 1u);
}

TEST_CASE("netstack full card: the datagrams that wait for an IPv4 neighbor which never answers "
          "leave room for another neighbor's") {
  pair on;
  auto& late = on.lan.add_host(4);
  net::udp6_socket there = late.net.udp6_bind(6000);
  on.lan.ex.spawn(count_arrivals(there, on.pool, on.arrived));
  const io::ipv6_endpoint nobody(io::ipv4_endpoint{addr(77), 6000});
  const io::ipv6_endpoint living(io::ipv4_endpoint{addr(4), 6000});
  for (std::size_t i = 0; i < 16; ++i)
    CHECK(on.send(nobody, 100).status.has_value());
  CHECK(on.send(living, 201).status.has_value());
  CHECK(on.send(living, 202).status.has_value());
  // The first takes the place of the other's oldest, and the second that of the first.
  CHECK_EQ(on.ours.net.stats().arp_pending_dropped, 2u);
  on.later();
  CHECK(on.arrived == std::vector<std::size_t>{202});
  there.close();
  on.later();
}

TEST_CASE("netstack full card: a datagram in fragments waits for an IPv4 neighbor and goes whole") {
  pair on;
  auto& late = on.lan.add_host(4);
  net::udp6_socket there = late.net.udp6_bind(6000);
  late.net.enable_reassembly(on.pool);
  on.lan.ex.spawn(count_arrivals(there, on.pool, on.arrived));
  CHECK(on.send(io::ipv6_endpoint(io::ipv4_endpoint{addr(4), 6000}), 8000).status.has_value());
  on.later();
  CHECK(on.arrived == std::vector<std::size_t>{8000});
  there.close();
  on.later();
}

namespace {
constexpr std::size_t stream_bytes = 4000;

template <class Stream>
Stream& stream_of(io::result<Stream>& made) {
  REQUIRE(made.has_value());
  return *made;
}

// Connects with connect(), and when `write` says so writes all at once.
template <class Connect>
task<void> write_when(Connect connect, io::cancel_token write, network& lan) {
  std::vector<std::byte> bytes(stream_bytes, std::byte{0x5a});
  auto made = co_await connect();
  auto& to = stream_of(made);
  co_await io::pause_until(lan.ex, lan.w.now() + seconds(10), write);
  lease all = lease::borrow(bytes);
  all.commit(static_cast<std::uint32_t>(bytes.size()));
  (void)co_await to.write(std::move(all), {}, io::flush);
  to.close();
}
template <class Listener>
task<void> read_all(Listener& door, std::size_t& got) {
  auto made = co_await door.accept();
  auto& from = stream_of(made);
  std::vector<std::byte> room(2000);
  while (true) {
    const auto some = co_await from.read(lease::borrow(room));
    if (!some.status || *some.status == 0)
      break;
    got += *some.status;
  }
}
} // namespace

TEST_CASE("netstack full card: TCP keeps what the card refuses or breaks on, and sends it when the "
          "card is back") {
  for (const io::error says : {io::error::no_buffer_space, io::error::io_failure}) {
    for (const bool six : {false, true}) {
      pair on;
      net::stack& ours = on.ours.net;
      auto door4 = on.theirs.net.tcp_listen(7000);
      auto door6 = on.theirs.net.tcp6_listen(7001);
      io::cancel_source write;
      std::size_t got = 0;
      if (six) {
        on.lan.ex.spawn(read_all(door6, got));
        on.lan.ex.spawn(write_when([&] { return ours.tcp6_connect({on.six().address(), 7001}); },
                                   write.token(), on.lan));
      } else {
        on.lan.ex.spawn(read_all(door4, got));
        on.lan.ex.spawn(
            write_when([&] { return ours.tcp_connect({addr(3), 7000}); }, write.token(), on.lan));
      }
      on.later();
      {
        full_card card(ours);
        card.says = says;
        card.tells_room = false;
        write.request_cancel();
        for (int i = 0; i < 15; ++i) // 300 ms
          on.later();
        CHECK(card.refused > 1u); // the stack itself tries again, without a timer of TCP's
      }
      CHECK_EQ(got, 0u);
      for (int i = 0; i < 5; ++i) // the pause between two tries is 64 ms at most
        on.later();
      CHECK_EQ(got, stream_bytes);
      // The data went by the stack's own tries, and not by a retransmission. It does not show that
      // a longer fault leaves that timer alone: the tail loss probe arms it anew, so here it may
      // just not be due yet, and in a fault that lasts it does run out.
      CHECK_EQ(ours.stats().tcp_rto_expiries, 0u);
    }
  }
}

TEST_CASE("netstack full card: TCP output that waits goes at once when its stack is told of room") {
  for (const bool told : {false, true}) {
    pair on;
    net::stack& ours = on.ours.net;
    auto door = on.theirs.net.tcp_listen(7000);
    io::cancel_source write;
    std::size_t got = 0;
    on.lan.ex.spawn(read_all(door, got));
    on.lan.ex.spawn(
        write_when([&] { return ours.tcp_connect({addr(3), 7000}); }, write.token(), on.lan));
    on.later();
    {
      full_card card(ours);
      card.tells_room = false;
      write.request_cancel();
      for (int i = 0; i < 14; ++i) // 280 ms: the stack's own tries are 64 ms apart by now
        on.later();
    }
    if (told)
      ours.retry_output();
    on.later(); // the next of its own tries comes after this
    CHECK_EQ(got, told ? stream_bytes : 0u);
  }
}

TEST_CASE("netstack full card: many connects to an IPv4 neighbor that never answers delay no other "
          "connection") {
  pair on;
  net::stack& ours = on.ours.net;
  auto door = on.theirs.net.tcp_listen(7000);
  io::cancel_source write, give_up;
  std::size_t got = 0;
  on.lan.ex.spawn(read_all(door, got));
  on.lan.ex.spawn(
      write_when([&] { return ours.tcp_connect({addr(3), 7000}); }, write.token(), on.lan));
  on.later();
  const auto connect = [](net::stack& from, io::cancel_token stop) -> task<void> {
    (void)co_await from.tcp_connect({addr(9), 7000}, stop);
  };
  for (int i = 0; i < 40; ++i) // and sixteen places to wait for the address in
    on.lan.ex.spawn(connect(ours, give_up.token()));
  for (int i = 0; i < 10; ++i) // a pause between two tries would have grown to its longest
    on.later();
  CHECK_EQ(ours.stats().tcp_output_blocked, 0u);
  write.request_cancel();
  const instant begun = on.lan.w.now();
  on.lan.run_until([&] { return got == stream_bytes; }, seconds(1));
  CHECK_EQ(got, stream_bytes);
  CHECK(on.lan.w.now() - begun < milliseconds(2));
  give_up.request_cancel();
  on.later();
}

TEST_CASE("netstack full card: a connection to an IPv4 neighbor that isn't known yet is made at "
          "once while all places are another's, who never answers") {
  pair on;
  auto& late = on.lan.add_host(4);
  auto door = late.net.tcp_listen(7000);
  for (std::size_t i = 0; i < 16; ++i)
    (void)on.send(io::ipv6_endpoint(io::ipv4_endpoint{addr(77), 6000}), 100);
  std::size_t got = 0;
  io::cancel_source write;
  write.request_cancel();
  on.lan.ex.spawn(read_all(door, got));
  const instant begun = on.lan.w.now();
  on.lan.ex.spawn(
      write_when([&] { return on.ours.net.tcp_connect({addr(4), 7000}); }, write.token(), on.lan));
  on.lan.run_until([&] { return got == stream_bytes; }, seconds(5));
  CHECK_EQ(got, stream_bytes);
  CHECK(on.lan.w.now() - begun < milliseconds(100)); // a lost SYN goes again after a second
}

namespace {
// Writes more than the other side takes, which reads nothing, until the write ends or throws.
template <class Connect>
task<void> write_too_much(Connect connect, std::optional<errc>& out) {
  std::vector<std::byte> bytes(1 << 20);
  auto made = co_await connect();
  auto& to = stream_of(made);
  lease all = lease::borrow(bytes);
  all.commit(static_cast<std::uint32_t>(bytes.size()));
  out = errc::canceled;
  try {
    (void)co_await io::write_all(to, std::move(all));
  } catch (const connection_failure& e) {
    out = e.code();
  }
}
template <class Listener>
task<void> read_nothing(Listener& door, network& lan, io::cancel_token stop) {
  auto made = co_await door.accept();
  (void)stream_of(made);
  co_await io::pause_until(lan.ex, instant::max(), stop);
}
} // namespace

TEST_CASE(
    "netstack full card: a connection behind a closed window ends when its card is broken for "
    "good, and not when the card is full as long") {
  tcp::config few;
  few.max_retransmissions = 3; // it ends after some 20 s
  for (const io::error says : {io::error::no_buffer_space, io::error::io_failure})
    for (const bool six : {false, true}) {
      pair on(few);
      net::stack& ours = on.ours.net;
      auto door4 = on.theirs.net.tcp_listen(7000);
      auto door6 = on.theirs.net.tcp6_listen(7001);
      io::cancel_source stop;
      std::optional<errc> ended;
      if (six) {
        on.lan.ex.spawn(read_nothing(door6, on.lan, stop.token()));
        on.lan.ex.spawn(
            write_too_much([&] { return ours.tcp6_connect({on.six().address(), 7001}); }, ended));
      } else {
        on.lan.ex.spawn(read_nothing(door4, on.lan, stop.token()));
        on.lan.ex.spawn(write_too_much([&] { return ours.tcp_connect({addr(3), 7000}); }, ended));
      }
      for (int i = 0; i < 10; ++i) // the window shuts
        on.later();
      CHECK(ended == errc::canceled);
      std::optional<full_card> card(std::in_place, ours);
      card->says = says;
      // Less than a minute: then the other side's address is forgotten, and a full card takes no
      // question for it either.
      on.lan.run_until([&] { return ended != errc::canceled; }, seconds(45));
      const bool broken = says == io::error::io_failure;
      CHECK(ended == (broken ? errc::timed_out : errc::canceled));
      card.reset();
      stop.request_cancel(); // the other side leaves, and a connection that is left is reset
      on.lan.run_until([&] { return ended != errc::canceled; }, seconds(60));
      CHECK(ended != errc::canceled);
    }
}

TEST_CASE("netstack full card: what a broken card gets is lost, as on a cable that is out") {
  pair on;
  full_card card(on.ours.net);
  card.says = io::error::io_failure;
  for (const io::ipv6_endpoint& whom : {pair::four(), on.six()})
    CHECK(on.send(whom, 100).status.has_value());
  CHECK_EQ(card.refused, 2u);
  on.later();
  CHECK(on.arrived.empty());
}
