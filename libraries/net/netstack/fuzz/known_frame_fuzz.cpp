// knows_frame (vtr/net/known_frame.hpp), which reads frames of strangers with the tables of a
// stack. Byte 0 chooses one of the frames that a client sent to this stack: over IPv4 and IPv6 a
// SYN, an ACK, text on the connection, a datagram, and SYNs to a port where nobody listens; or
// none, and the rest is the frame. Byte 1 says whether the IPv4 header gets a right checksum at the
// end. Then three bytes for each change: where (16 bits) and what; one behind the end cuts the
// frame there.
//
// It must not read outside the frame, must say the same twice, must change nothing, and no
// connection may take a frame that it said was not known.
#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <span>
#include <utility>
#include <vector>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/ip/ipv4.hpp>
#include <vtr/net/known_frame.hpp>
#include <vtr/net/stack.hpp>
#include <vtr/net/tcp_buffer_pools.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

using namespace vtr;

namespace {
using bytes = std::vector<std::byte>;

void require(bool ok) {
  if (!ok)
    std::abort();
}

struct hand_clock {
  time::instant at{1'000'000'000};
  time::instant now() const noexcept { return at; }
};
constexpr net::stack_protocols both{.ipv6 = true};
constexpr auto server_ip = io::ipv4_address::from_octets(10, 0, 0, 2);

struct machine {
  machine(hand_clock& clock, std::uint8_t last)
      : config(settings(last)),
        stack(config, limits(),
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
  static net::stack_config settings(std::uint8_t last) {
    net::stack_config c{.secret = random::key{last, last}};
    c.mac = io::mac_address{{2, 0, 0, 0, 0, last}};
    c.ip = {io::ipv4_address::from_octets(10, 0, 0, last), 24, {}};
    c.ipv6_dad_transmits = 0;
    return c;
  }
  static net::stack_limits limits() {
    net::stack_limits all;
    all.connections = 4;
    all.ipv6_addresses = 2;
    all.ipv6_neighbors = 4;
    return all;
  }
  void input(const bytes& frame, bool checksum_ok = false) {
    lease copy = frames.try_acquire();
    if (copy.empty() || frame.size() > copy.capacity())
      return;
    copy.clear();
    if (!frame.empty())
      std::memcpy(copy.append(static_cast<std::uint32_t>(frame.size())).data(), frame.data(),
                  frame.size());
    stack.input(std::move(copy), checksum_ok);
  }
  paged_buffer_pool<> frames{2048};
  net::stack_config config;
  net::tcp_buffer_pools<> buffers{config};
  std::vector<bytes> sent;
  net::protocol_stack<both> stack;
};

// A server that listens at port 80 and has a socket at 53, and a client that talked to it.
struct two_machines {
  two_machines() {
    run();
    const std::array<io::ipv6_address, 2> places{io::ipv6_address::mapped(server_ip),
                                                 server.stack.ipv6_link_local()};
    for (std::size_t i = 0; i < places.size(); ++i) {
      loop.spawn(hear(door, theirs[i]));
      loop.spawn(talk({places[i], 80}, ours[i]));
      loop.spawn(send({places[i], 53}));
      loop.spawn(talk({places[i], 81}, nobody));
      run();
    }
  }
  void run() {
    for (bool any = true; any;) {
      any = loop.run_ready(1000) != 0;
      any |= client.stack.poll();
      any |= server.stack.poll();
      for (const bytes& frame : std::exchange(client.sent, {})) {
        server.input(frame);
        shown.push_back(frame);
        any = true;
      }
      for (const bytes& frame : std::exchange(server.sent, {})) {
        client.input(frame);
        any = true;
      }
    }
  }
  task<void> talk(io::ipv6_endpoint to, std::optional<net::tcp6_stream>& stream) {
    try {
      auto made = co_await client.stack.tcp6_connect(to);
      if (!made)
        co_return;
      stream.emplace(std::move(*made));
    } catch (const failure&) { // refused
      co_return;
    }
    lease text = client.frames.try_acquire();
    text.append(20);
    (void)co_await stream->write(std::move(text), {}, io::write_option::flush);
  }
  static task<void> hear(net::tcp6_listener& at, std::optional<net::tcp6_stream>& stream) {
    auto got = co_await at.accept();
    if (got)
      stream.emplace(std::move(*got));
  }
  task<void> send(io::ipv6_endpoint to) {
    lease text = client.frames.try_acquire();
    text.append(10);
    (void)co_await from.send_to(std::move(text), to);
  }

  hand_clock clock;
  exec::executor loop{time::clock_ref(clock)};
  machine client{clock, 1}, server{clock, 2};
  std::vector<bytes> shown; // the client's frames
  net::tcp6_listener door = server.stack.tcp6_listen(80);
  net::udp6_socket socket = server.stack.udp6_bind(53), from = client.stack.udp6_bind(5000);
  std::array<std::optional<net::tcp6_stream>, 2> theirs, ours;
  std::optional<net::tcp6_stream> nobody;
};

// What only a connection that took a segment changes.
std::array<std::uint64_t, 5> taken(net::stack& on) {
  const auto& it = on.stats();
  return {it.tcp_segments_in, it.tcp_syn_cookies_sent, it.tcp_syn_cookies_accepted, it.tcp_closed,
          it.path_mtu_lowered};
}

bytes changed(const std::vector<bytes>& shown, std::span<const std::uint8_t> how) {
  const auto rest = how.subspan(2);
  if (how[0] % (shown.size() + 1) == shown.size()) {
    const auto raw = std::as_bytes(rest);
    return {raw.begin(), raw.end()};
  }
  bytes frame = shown[how[0] % (shown.size() + 1)];
  for (std::size_t i = 0; i + 3 <= rest.size(); i += 3) {
    const std::size_t at = static_cast<std::size_t>(rest[i] << 8 | rest[i + 1]);
    if (at < frame.size())
      frame[at] = std::byte{rest[i + 2]};
    else
      frame.resize(at % (frame.size() + 1));
  }
  if ((how[1] & 1) != 0 && frame.size() > 14 && frame[12] == std::byte{8}) {
    const std::size_t size = (std::to_integer<std::size_t>(frame[14]) & 15) * 4;
    if (size >= 20 && frame.size() >= 14 + size) {
      frame[24] = frame[25] = std::byte{0};
      const std::uint16_t sum = ip::checksum(std::span(frame).subspan(14, size));
      frame[24] = std::byte(static_cast<std::uint8_t>(sum >> 8));
      frame[25] = std::byte(static_cast<std::uint8_t>(sum));
    }
  }
  return frame;
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size < 2 || size > 2000)
    return 0;
  two_machines it;
  require(it.theirs[0] && it.theirs[1]);
  bytes frame = changed(it.shown, {data, size});
  frame.shrink_to_fit(); // so a read past it is out of bounds for ASan
  net::stack& server = it.server.stack;
  const auto before = taken(server);
  const bool knows = net::knows_frame(server, frame);
  require(net::knows_frame(server, frame) == knows);
  require(taken(server) == before && it.server.sent.empty());
  it.server.input(frame, true);
  require(knows || taken(server) == before);
  return 0;
}
