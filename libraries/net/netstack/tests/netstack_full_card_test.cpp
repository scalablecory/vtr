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
#include <vtr/io/error.hpp>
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

  pair() : ours(lan.add_host(2)), theirs(lan.add_host(3)) {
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
    const auto ask = [](pair& all, io::ipv6_address to, io::cancel_token until,
                        std::optional<io::error>& out) -> task<void> {
      const auto back = co_await all.ours.net.ping(to, 1, 1, {}, until);
      out = back.status ? io::error{} : back.status.error();
    };
    {
      full_card card(on.ours.net);
      on.lan.ex.spawn(ask(on, whom, stop.token(), said));
      on.later();
      CHECK(said == io::error::no_buffer_space);
      stop.request_cancel();
      on.later();
    }
    said.reset();
    on.lan.ex.spawn(ask(on, whom, {}, said));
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
  for (std::size_t i = 0; i < 16; ++i)
    CHECK(on.send(nobody, 100).status.has_value());
  CHECK(refused(on.send(nobody, 100), 100));
  CHECK_EQ(on.ours.net.stats().arp_pending_dropped, 1u);
  // So many neighbors are being asked for that there is no place to remember another.
  pair next;
  std::size_t taken = 0;
  for (std::uint8_t i = 0; i < 16; ++i)
    taken +=
        next.send(io::ipv6_endpoint(io::ipv4_endpoint{addr(100 + i), 6000}), 100).status.has_value()
            ? 1
            : 0;
  CHECK_EQ(next.ours.net.stats().arp_pending_dropped, 16 - taken);
  CHECK(taken < 16u);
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
        for (int i = 0; i < 15; ++i) // 300 ms, more than a retransmission would wait
          on.later();
        CHECK(card.refused > 1u);
      }
      CHECK_EQ(got, 0u);
      for (int i = 0; i < 5; ++i) // the pause between two tries is 64 ms at most
        on.later();
      CHECK_EQ(got, stream_bytes);
      CHECK_EQ(ours.stats().tcp_rto_expiries, 0u);
    }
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
