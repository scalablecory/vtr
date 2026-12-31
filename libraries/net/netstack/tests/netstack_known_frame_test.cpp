// knows_frame (vtr/net/known_frame.hpp), held against what the stack does with the same frame: it
// is told that a stack does not know a frame exactly when that stack then refuses it, with a
// reset, a port unreachable, or a count of an ICMP error that concerns nobody. A client talks to
// one of two stacks that share an address, and each of its frames is shown to both.
#include <array>
#include <cstdint>
#include <cstring>
#include <optional>
#include <utility>
#include <vector>
#include <vtr/coro/task.hpp>
#include <vtr/ethernet/ethernet.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/ip/icmp6.hpp>
#include <vtr/ip/ipv4.hpp>
#include <vtr/ip/ipv6.hpp>
#include <vtr/net/known_frame.hpp>
#include <vtr/net/stack.hpp>
#include <vtr/net/tcp_buffer_pools.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;

namespace {
using bytes = std::vector<std::byte>;

struct hand_clock {
  time::instant at{1'000'000'000};
  time::instant now() const noexcept { return at; }
};

constexpr net::stack_protocols both{.ipv6 = true};
constexpr io::mac_address server_mac{{2, 0, 0, 0, 0, 2}}, client_mac{{2, 0, 0, 0, 0, 1}};
constexpr auto server_ip = io::ipv4_address::from_octets(10, 0, 0, 2);
constexpr auto client_ip = io::ipv4_address::from_octets(10, 0, 0, 1);

// A stack whose frames go to `sent`.
struct machine {
  machine(hand_clock& clock, io::mac_address mac, io::ipv4_address ip, std::uint64_t seed,
          std::size_t connections = 8)
      : config(settings(mac, ip, seed)),
        stack(config, limits(connections),
              net::ipv6_config{.stable_secret = random::key{7, 7}, .reassembly = frames},
              time::clock_ref(clock), frames, buffers.pools()) {
    stack.attach(
        [](void* to, lease frame, std::uint32_t) noexcept -> io::result<void> {
          const auto b = frame.bytes();
          static_cast<machine*>(to)->sent.emplace_back(b.begin(), b.end());
          return {};
        },
        this, {});
  }
  static net::stack_config settings(io::mac_address mac, io::ipv4_address ip, std::uint64_t seed) {
    net::stack_config c{.secret = random::key{seed, seed + 1}};
    c.mac = mac;
    c.ip = {ip, 24, {}};
    c.ipv6_dad_transmits = 0;
    return c;
  }
  static net::stack_limits limits(std::size_t connections) {
    net::stack_limits all;
    all.connections = connections;
    all.ipv6_addresses = 2;
    all.ipv6_neighbors = 4;
    return all;
  }
  void input(const bytes& frame) {
    lease copy = frames.try_acquire();
    std::memcpy(copy.append(static_cast<std::uint32_t>(frame.size())).data(), frame.data(),
                frame.size());
    stack.input(std::move(copy));
  }
  // How often it has refused a frame.
  std::uint64_t refused() {
    const auto& four = stack.stats();
    const auto& six = *stack.ipv6_stats();
    return four.tcp_resets_sent + four.udp_no_port + four.icmp_errors_ignored + six.udp_no_port +
           six.errors_ignored;
  }
  paged_buffer_pool<> frames{2048};
  net::stack_config config;
  net::tcp_buffer_pools<> buffers{config};
  std::vector<bytes> sent;
  net::protocol_stack<both> stack;
};

struct lab {
  explicit lab(std::size_t connections = 8)
      : first(clock, server_mac, server_ip, 100, connections) {
    run(); // they make their link-local addresses
    known = unknown = 0;
  }
  hand_clock clock;
  exec::executor loop{time::clock_ref(clock)};
  machine client{clock, client_mac, client_ip, 300};
  machine first;                                     // whom the client talks to
  machine second{clock, server_mac, server_ip, 200}; // whose answers go nowhere
  unsigned known = 0, unknown = 0, wrong = 0;
  std::vector<bytes> shown; // the client's frames, all of them

  // One frame of the client's for a server: what it says of it is what it does.
  void show(machine& to, const bytes& frame) {
    const bool says = net::knows_frame(to.stack, frame);
    const std::uint64_t before = to.refused();
    to.input(frame);
    const bool took = to.refused() == before;
    ++(says ? known : unknown);
    if (says != took)
      ++wrong;
  }
  // Until nobody has anything to say.
  void run() {
    for (bool any = true; any;) {
      any = loop.run_ready(1000) != 0;
      any |= client.stack.poll();
      any |= first.stack.poll();
      any |= second.stack.poll();
      for (const bytes& frame : std::exchange(client.sent, {})) {
        show(first, frame);
        show(second, frame);
        shown.push_back(frame);
        any = true;
      }
      for (const bytes& frame : std::exchange(first.sent, {})) {
        client.input(frame);
        any = true;
      }
      second.sent.clear();
    }
  }
};

io::ipv6_address place(lab& all, bool six) {
  return six ? all.first.stack.ipv6_link_local() : io::ipv6_address::mapped(server_ip);
}

task<void> say(lab& all, io::ipv6_endpoint to, std::optional<net::tcp6_stream>& stream, bool& ok) {
  try {
    auto made = co_await all.client.stack.tcp6_connect(to);
    if (!made)
      co_return;
    stream.emplace(std::move(*made));
  } catch (const connection_failure&) { // refused
    co_return;
  }
  lease text = all.client.frames.try_acquire();
  text.append(100);
  const auto sent = co_await io::write_all(*stream, std::move(text));
  ok = sent.status.has_value();
}
task<void> hear(lab& all, net::tcp6_listener& door, std::optional<net::tcp6_stream>& stream,
                std::size_t& heard) {
  auto got = co_await door.accept();
  if (!got)
    co_return;
  stream.emplace(std::move(*got));
  const auto read = co_await stream->read(all.first.frames.try_acquire());
  heard = read.status.value_or(0); // NOLINT(value-call)
}
task<void> send(net::udp6_socket& from, buffer_pool& frames, io::ipv6_endpoint to) {
  lease text = frames.try_acquire();
  text.append(10);
  (void)co_await from.send_to(std::move(text), to);
}

// The last frame of protocol `proto` (IP's number) that a machine sent.
bytes last_of(const std::vector<bytes>& sent, bool six, std::uint8_t proto) {
  for (std::size_t i = sent.size(); i-- != 0;) {
    const bytes& f = sent[i];
    if (f[12] == (six ? std::byte{0x86} : std::byte{0x08}) && f[13] != std::byte{6} &&
        f[six ? 20 : 23] == std::byte{proto})
      return f;
  }
  return {};
}
// "Port unreachable" from the client for a frame that a server sent it.
bytes unreachable(const bytes& about, bool six) {
  const std::span<const std::byte> quoted = std::span(about).subspan(14);
  bytes f(14 + (six ? 40 : 20) + 8 + quoted.size());
  ethernet::write(f, {server_mac, client_mac, six ? ethernet::type_ipv6 : ethernet::type_ipv4});
  const std::span<std::byte> ip = std::span(f).subspan(14);
  if (!six) {
    ip::header h;
    h.total_length = static_cast<std::uint16_t>(ip.size());
    h.protocol = ip::proto::icmp;
    h.source = client_ip;
    h.destination = server_ip;
    ip::write(ip, h);
    ip[20] = std::byte{3};
    ip[21] = std::byte{3};
    std::memcpy(&ip[28], quoted.data(), quoted.size());
    ip::icmp::seal(ip.subspan(20));
    return f;
  }
  const auto pk = ip::v6::parse(quoted, nullptr);
  ip::v6::header h;
  h.payload_length = static_cast<std::uint16_t>(ip.size() - 40);
  h.next_header = ip::v6::next::icmp6;
  h.source = pk->h.destination;
  h.destination = pk->h.source;
  ip::v6::write(ip, h);
  (void)ip::icmp6::write_error(ip.subspan(40), 1, 4, 0, quoted);
  ip::icmp6::seal(h.source, h.destination, ip.subspan(40));
  return f;
}

void connection(bool six) {
  lab all;
  std::optional<net::tcp6_stream> theirs, ours;
  auto door = all.first.stack.tcp6_listen(80);
  auto other = all.second.stack.tcp6_listen(81);
  bool sent = false;
  std::size_t heard = 0;
  all.loop.spawn(hear(all, door, ours, heard));
  all.loop.spawn(say(all, {place(all, six), 80}, theirs, sent));
  all.run();
  CHECK(sent);
  CHECK_EQ(heard, 100u);
  CHECK(all.unknown >= 3u); // the second one: a SYN, an ACK, the text
  CHECK_EQ(all.wrong, 0u);
  // The same without a listener, whose connection is still open.
  door.close();
  theirs->shutdown_write();
  all.run();
  CHECK_EQ(all.wrong, 0u);
  ours->close();
  theirs->close();
  all.run();
  CHECK_EQ(all.wrong, 0u);
  // Nobody listens there any more, and at the other one's port only that one does.
  const unsigned before = all.unknown;
  std::optional<net::tcp6_stream> none;
  all.loop.spawn(say(all, {place(all, six), 80}, none, sent));
  all.run();
  CHECK_EQ(all.unknown, before + 2);
  const unsigned knew = all.known;
  all.loop.spawn(say(all, {place(all, six), 81}, none, sent));
  all.run();
  CHECK_EQ(all.known, knew + 1);
  CHECK_EQ(all.wrong, 0u);
}

void datagrams(bool six) {
  lab all;
  auto from = all.client.stack.udp6_bind(5000);
  auto here = all.first.stack.udp6_bind(53);
  all.loop.spawn(send(from, all.client.frames, {place(all, six), 53}));
  all.run();
  CHECK_EQ(all.wrong, 0u);
  CHECK_EQ(all.unknown, 1u); // the second one
  all.loop.spawn(send(from, all.client.frames, {place(all, six), 54}));
  all.run();
  CHECK_EQ(all.wrong, 0u);
  CHECK_EQ(all.unknown, 3u);
  // An error about a datagram that the first one sent.
  const io::ipv6_address client =
      six ? all.client.stack.ipv6_link_local() : io::ipv6_address::mapped(client_ip);
  all.loop.spawn(send(here, all.first.frames, {client, 999}));
  all.run(); // the client has no socket there, and says so
  CHECK_EQ(all.unknown, 4u);
  CHECK_EQ(all.wrong, 0u);
}

// A server whose table is full answers with a cookie, and takes the connection when it comes back.
void cookie(bool six) {
  lab all(1);
  auto door = all.first.stack.tcp6_listen(80);
  auto other = all.second.stack.tcp6_listen(80);
  std::array<std::optional<net::tcp6_stream>, 2> streams;
  std::array<bool, 2> sent{};
  all.loop.spawn(say(all, {place(all, six), 80}, streams[0], sent[0]));
  all.run();
  const unsigned before = all.unknown;
  all.loop.spawn(say(all, {place(all, six), 80}, streams[1], sent[1]));
  all.run();
  CHECK_EQ(all.first.stack.stats().tcp_syn_cookies_sent, 1u);
  CHECK(all.unknown == before); // the second one listens there too, and has a connection of its own
  CHECK_EQ(all.wrong, 0u);
  // The acknowledgment, for a stack with the listener that did not send that cookie.
  lab others;
  auto third = others.second.stack.tcp6_listen(80);
  const bytes back = last_of(all.shown, six, 6); // with the text: the first one had no room for it
  REQUIRE(!back.empty());
  CHECK(net::knows_frame(all.first.stack, back));
  CHECK(!net::knows_frame(others.second.stack, back));
}

void error_about_a_connection(bool six) {
  lab all;
  auto door = all.client.stack.tcp6_listen(80);
  const io::ipv6_address client =
      six ? all.client.stack.ipv6_link_local() : io::ipv6_address::mapped(client_ip);
  std::optional<net::tcp6_stream> made;
  all.loop.spawn(
      [](net::stack& on, io::ipv6_endpoint to, std::optional<net::tcp6_stream>& out) -> task<void> {
        auto got = co_await on.tcp6_connect(to);
        if (got)
          out.emplace(std::move(*got));
      }(all.first.stack, {client, 80}, made));
  all.run();
  REQUIRE(made.has_value());
  lease text = all.first.frames.try_acquire();
  text.append(5);
  all.loop.spawn([](net::tcp6_stream& at, lease what) -> task<void> {
    (void)co_await at.write(std::move(what), {}, io::flush);
  }(*made, std::move(text)));
  (void)all.loop.run_ready(10);
  const bytes error = unreachable(last_of(all.first.sent, six, 6), six);
  all.show(all.second, error);
  CHECK(!net::knows_frame(all.second.stack, error));
  CHECK(net::knows_frame(all.first.stack, error));
  all.show(all.first, error);
  CHECK_EQ(all.wrong, 0u);
}
} // namespace

TEST_CASE("knows_frame: a connection, its listener, and a port where nobody listens") {
  connection(false);
  connection(true);
}

TEST_CASE("knows_frame: a datagram for a socket, for none, and an error about one") {
  datagrams(false);
  datagrams(true);
}

TEST_CASE("knows_frame: an acknowledgment that returns a cookie is known where it was made") {
  cookie(false);
  cookie(true);
}

TEST_CASE("knows_frame: an ICMP error is known where the connection is that it is about") {
  error_about_a_connection(false);
  error_about_a_connection(true);
}

TEST_CASE("knows_frame: what is for no connection or socket, or malformed, is for who has it") {
  lab all;
  CHECK(net::knows_frame(all.first.stack, bytes(5)));
  bytes arp(60);
  ethernet::write(arp, {server_mac, client_mac, ethernet::type_arp});
  CHECK(net::knows_frame(all.first.stack, arp));
  for (const std::uint16_t type : {ethernet::type_ipv4, ethernet::type_ipv6}) {
    bytes f(60);
    ethernet::write(f, {server_mac, client_mac, type});
    CHECK(net::knows_frame(all.first.stack, f));
  }
}
