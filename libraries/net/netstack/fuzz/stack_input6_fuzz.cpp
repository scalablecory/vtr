// Everything the wire can send the native stack's IPv6 side: the input is a program of
// frames, time steps and application sends. Frames are raw Ethernet, IPv6 with any next
// header and extension bytes, ICMPv6 of every type the stack reads (neighbor discovery,
// router advertisements, redirects, MLD queries, errors quoting anything) with valid
// checksums, UDP with valid checksums, fragments of anything, and TCP segments to a
// listening server whose numbers track the connection. An application accepts connections,
// reads and answers, and sends datagrams of any size (resolution, path MTU, fragments). The
// stack must not crash; after cancelling the application and running out the timers, every
// buffer is back in its pool. A send's invalid_argument (no source address for the
// destination) is caught at its call; any other exception escapes and fails the run.
#include <cstdint>
#include <cstring>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/ethernet/ethernet.hpp>
#include <vtr/ip/icmp6.hpp>
#include <vtr/ip/ipv6.hpp>
#include <vtr/net/stack.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/tcp/tcp.hpp>
#include <vtr/udp/udp.hpp>

using namespace vtr;
namespace v6 = vtr::ip::v6;
namespace icmp6 = vtr::ip::icmp6;

namespace {

// A buffer, or an empty lease when the pool has none left.
lease lent(buffer_pool& pool) { return pool.available() != 0 ? pool.try_acquire() : lease{}; }

const io::mac_address our_mac{{0x02, 0, 0, 0, 0, 0x02}};
const io::mac_address peer_mac{{0x02, 0, 0, 0, 0, 0x99}};
const io::ipv6_address peer_ll = io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 0x99);
const io::ipv6_address far = io::ipv6_address::from_groups(0x2001, 0xdb8, 9, 0, 0, 0, 0, 5);
constexpr std::uint16_t peer_ports = 4;

constexpr net::stack_limits limits = [] {
  net::stack_limits l;
  l.ipv6_addresses = 4;
  l.ipv6_neighbors = 4;
  l.ipv6_groups = 2;
  l.connections = 8;
  return l;
}();

struct input {
  const std::uint8_t* p;
  std::size_t n;
  std::uint8_t u8() noexcept {
    if (!n)
      return 0;
    --n;
    return *p++;
  }
  std::uint16_t u16() noexcept { return static_cast<std::uint16_t>(u8() | (u8() << 8)); }
  std::uint32_t u32() noexcept { return u16() | (std::uint32_t{u16()} << 16); }
  std::span<const std::byte> bytes(std::size_t k) noexcept {
    k = k < n ? k : n;
    std::span<const std::byte> r(reinterpret_cast<const std::byte*>(p), k);
    p += k;
    n -= k;
    return r;
  }
};

struct manual_clock {
  time::instant t{1'000'000'000};
  time::instant now() const noexcept { return t; }
};

// What the stack sent each peer port last: the next sequence number it will use.
struct wire {
  std::uint32_t server_next[peer_ports]{};
  std::uint32_t peer_next[peer_ports]{};
  static io::result<void> transmit(void* ctx, vtr::lease f, std::uint32_t) noexcept {
    auto* w = static_cast<wire*>(ctx);
    auto b = f.bytes();
    constexpr std::size_t t0 = ethernet::header_size + v6::header_size;
    if (b.size() < t0 + 20 || load_be16(b.data() + 12) != ethernet::type_ipv6 ||
        std::to_integer<std::uint8_t>(b[ethernet::header_size + 6]) != v6::next::tcp)
      return {};
    const auto* t = b.data() + t0;
    const std::uint16_t dport = load_be16(t + 2);
    if (dport < 40000 || dport >= 40000 + peer_ports)
      return {};
    const std::size_t doff = (std::to_integer<std::size_t>(t[12]) >> 4) * 4;
    const std::size_t len = load_be16(b.data() + ethernet::header_size + 4);
    const std::size_t payload = len > doff ? len - doff : 0;
    const auto fl = std::to_integer<std::uint8_t>(t[13]);
    w->server_next[dport - 40000] = load_be32(t + 4) + static_cast<std::uint32_t>(payload) +
                                    ((fl & tcp::flag::syn) ? 1u : 0u) +
                                    ((fl & tcp::flag::fin) ? 1u : 0u);
    return {};
  }
};

struct app {
  buffer_pool* pool;
  io::cancel_source stop;
  int live = 0;
};

// The stream's thrown failures are the wire's doing (a reset, a write after 'S' shut the
// stream): the connection ends; any other kind escapes and traps.
task<void> serve(app& a, net::tcp6_stream s) {
  ++a.live;
  try {
    for (;;) {
      auto r = co_await s.read(lent(*a.pool), a.stop.token());
      if (!r.status || *r.status == 0)
        break;
      const auto first = std::to_integer<std::uint8_t>(r.buffer.bytes()[0]);
      if (first == 'X')
        break;
      if (first == 'S')
        s.shutdown_write();
      lease out = lent(*a.pool);
      if (out.empty())
        continue;
      const auto n = static_cast<std::uint32_t>(r.buffer.size());
      std::memcpy(out.append(n).data(), r.buffer.bytes().data(), n);
      auto w = co_await s.write(std::move(out), a.stop.token());
      if (!w.status)
        break;
    }
  } catch (const vtr::connection_failure&) {
  } catch (const vtr::state_conflict&) {
  }
  s.close();
  --a.live;
}

task<void> accept_loop(app& a, net::tcp6_listener& l) {
  ++a.live;
  for (;;) {
    auto r = co_await l.accept(a.stop.token());
    if (!r) {
      if (r.error() == io::error::connection_aborted)
        continue;
      break;
    }
    start_detached(serve(a, std::move(*r)));
  }
  --a.live;
}

task<void> udp_sink(app& a, net::udp6_socket& s) {
  ++a.live;
  try {
    for (;;) {
      auto r = co_await s.receive_from(lent(*a.pool), a.stop.token());
      if (!r.status)
        break;
      (void)s.take_error();
    }
  } catch (const vtr::state_conflict&) { // the shutdown closed the socket under the receive
  }
  --a.live;
}

// The application's send of `size` bytes (it completes at once). A destination with no
// source address for it throws invalid_argument (address_unavailable), the lease back in
// its pool: the one kind caught here.
void send_datagram(net::udp6_socket& s, lease buffer, std::uint32_t size, io::ipv6_endpoint to) {
  std::memset(buffer.append(size).data(), 0x33, size);
  try {
    auto r = s.send_to(std::move(buffer), to).await_resume();
    r.buffer.reset();
  } catch (const vtr::invalid_argument&) {
  }
}

std::vector<std::byte> ipv6(const io::ipv6_address& src, const io::ipv6_address& dst,
                            std::uint8_t next, std::span<const std::byte> payload,
                            std::uint8_t hop = 255) {
  std::vector<std::byte> f(ethernet::header_size + v6::header_size + payload.size());
  ethernet::write(f, {dst.is_multicast() ? io::mac_address::for_ipv6_multicast(dst) : our_mac,
                      peer_mac, ethernet::type_ipv6});
  v6::header h;
  h.payload_length = static_cast<std::uint16_t>(payload.size());
  h.next_header = next;
  h.hop_limit = hop;
  h.source = src;
  h.destination = dst;
  v6::write(std::span(f).subspan(ethernet::header_size), h);
  if (!payload.empty())
    std::memcpy(f.data() + ethernet::header_size + v6::header_size, payload.data(), payload.size());
  return f;
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  input in{data, size};
  manual_clock clock;
  fixed_buffer_pool<2048, 48> tx, rx, app_pool, reasm;
  net::stack_config cfg{.secret = random::key{1, 2}};
  cfg.mac = our_mac;
  cfg.tcp_rx_buffer = 4096;
  cfg.tcp_tx_buffer = 4096;
  paged_buffer_pool<> tcp_rx(cfg.tcp_rx_buffer), tcp_tx(cfg.tcp_tx_buffer);
  wire w;
  {
    net::protocol_stack<net::protocols_of(limits)> st(
        cfg, limits, net::ipv6_config{.stable_secret = random::key{3, 4}, .reassembly = reasm},
        time::clock_ref(clock), tx, {tcp_rx, tcp_tx});
    io::packet_capabilities caps;
    caps.tx_checksum_offload = (in.u8() & 1) != 0;
    st.attach(&wire::transmit, &w, caps);
    // DAD passes for the link-local address (nobody answers).
    for (int i = 0; i < 4; ++i) {
      clock.t = clock.t + time::seconds(1);
      st.poll();
    }
    const io::ipv6_address ll = st.ipv6_link_local();
    if (ll.is_any())
      __builtin_trap();
    (void)st.join_group6(io::ipv6_address::from_groups(0xff02, 0, 0, 0, 0, 0, 0, 0xfb));
    auto listener = st.tcp6_listen(80);
    auto udp = st.udp6_bind(5353);
    app a{&app_pool, {}, 0};
    start_detached(accept_loop(a, listener));
    start_detached(udp_sink(a, udp));

    auto feed = [&](std::span<const std::byte> f, bool vouched) {
      lease l = lent(rx);
      if (f.empty() || l.empty() || f.size() > l.tailroom())
        return;
      std::memcpy(l.append(static_cast<std::uint32_t>(f.size())).data(), f.data(), f.size());
      st.input(std::move(l), vouched);
    };
    // Our addresses as a destination: link-local, all-nodes, solicited-node, a global one
    // (if SLAAC made it), or a foreign one.
    auto pick_dst = [&](std::uint8_t k) {
      switch (k % 5) {
      case 0:
        return ll;
      case 1:
        return io::ipv6_address::all_nodes();
      case 2:
        return io::ipv6_address::solicited_node(ll);
      case 3:
        for (const auto& s : st.ipv6_addresses())
          if (!s.address.is_link_local() && s.usable())
            return s.address;
        return ll;
      default:
        return far;
      }
    };

    std::vector<std::byte> payload;
    while (in.n) {
      const std::uint8_t op = in.u8();
      const bool vouched = (op & 0x80) != 0;
      switch (op & 7) {
      case 0: { // raw frame
        auto b = in.bytes(in.u16() % 1515);
        std::vector<std::byte> f(b.begin(), b.end());
        if (f.size() >= 14 && (op & 0x40)) {
          std::memcpy(f.data(), our_mac.bytes.data(), 6);
          store_be16(f.data() + 12, ethernet::type_ipv6);
        }
        feed(f, vouched);
        break;
      }
      case 1: { // IPv6, any next header, extension bytes and all
        const std::uint8_t next = in.u8();
        const auto dst = pick_dst(in.u8());
        auto b = in.bytes(in.u16() % 1440);
        feed(ipv6((op & 0x40) ? io::ipv6_address{} : peer_ll, dst, next, b, in.u8()), vouched);
        break;
      }
      case 2: { // ICMPv6 of a type the stack reads, checksummed
        static constexpr std::uint8_t types[] = {1,   2,   3,   4,   128, 129, 130, 131,
                                                 132, 133, 134, 135, 136, 137, 143};
        const std::uint8_t t = types[in.u8() % sizeof types];
        const auto dst = pick_dst(in.u8());
        auto b = in.bytes(in.u16() % 1200);
        payload.assign(4 + b.size(), std::byte{});
        payload[0] = std::byte{t};
        payload[1] = std::byte{in.u8()};
        if (!b.empty())
          std::memcpy(payload.data() + 4, b.data(), b.size());
        const auto src = (op & 0x40) ? io::ipv6_address{} : peer_ll;
        icmp6::seal(src, dst, payload);
        feed(ipv6(src, dst, v6::next::icmp6, payload, (op & 0x20) ? 64 : 255), vouched);
        break;
      }
      case 3: { // UDP, checksummed
        static constexpr std::uint16_t ports[] = {5353, 53, 547, 546, 7};
        const std::uint16_t dport = ports[in.u8() % 5];
        const auto dst = pick_dst(in.u8());
        auto b = in.bytes(in.u16() % 1400);
        payload.assign(udp::header_size + b.size(), std::byte{});
        if (!b.empty())
          std::memcpy(payload.data() + udp::header_size, b.data(), b.size());
        const auto len = static_cast<std::uint16_t>(payload.size());
        store_be16(payload.data(), 5353);
        store_be16(payload.data() + 2, dport);
        store_be16(payload.data() + 4, len);
        const auto c = ip::checksum_fold(
            ip::checksum_add(v6::pseudo_header_sum(peer_ll, dst, v6::next::udp, len), payload));
        store_be16(payload.data() + 6, (op & 0x40) ? 0 : (c == 0 ? 0xffff : c));
        feed(ipv6(peer_ll, dst, v6::next::udp, payload, 64), vouched);
        break;
      }
      case 4: { // a fragment of anything: small id space so packets collide and complete
        const std::uint8_t next = in.u8();
        const std::uint16_t offset = static_cast<std::uint16_t>(in.u16() & 0x1fff);
        const bool more = (op & 0x40) != 0;
        const std::uint32_t id = in.u8() % 4;
        auto b = in.bytes(in.u16() % 1400);
        payload.assign(v6::fragment_header_size + b.size(), std::byte{});
        v6::write_fragment_header(payload, next, offset, more, id);
        if (!b.empty())
          std::memcpy(payload.data() + v6::fragment_header_size, b.data(), b.size());
        feed(ipv6(peer_ll, pick_dst(in.u8()), v6::next::fragment, payload, 64), vouched);
        break;
      }
      case 5: { // TCP to the server, numbers tracking the connection
        const unsigned port = in.u8() % peer_ports;
        const std::uint8_t flags = in.u8();
        tcp::segment s;
        s.source_port = static_cast<std::uint16_t>(40000 + port);
        s.destination_port = (op & 0x40) ? in.u16() : 80;
        const auto seq_delta = static_cast<std::int8_t>(in.u8());
        const auto ack_delta = static_cast<std::int8_t>(in.u8());
        s.sequence = tcp::seq{w.peer_next[port] + static_cast<std::uint32_t>(seq_delta)};
        s.acknowledgment = tcp::seq{w.server_next[port] + static_cast<std::uint32_t>(ack_delta)};
        s.flags = flags;
        s.window = in.u16();
        if (flags & tcp::flag::syn) {
          s.mss = in.u16();
          const auto ws = in.u8();
          s.wscale = ws < 20 ? static_cast<std::int8_t>(ws) : -1;
          if (!(flags & tcp::flag::ack))
            w.peer_next[port] = in.u32();
          s.sequence = tcp::seq{w.peer_next[port]};
        }
        auto b = in.bytes(in.u16() % 1400);
        const std::size_t hl = tcp::header_length(s);
        payload.assign(hl + b.size(), std::byte{});
        if (!b.empty())
          std::memcpy(payload.data() + hl, b.data(), b.size());
        s.payload = std::span<const std::byte>(payload).subspan(hl);
        tcp::write(payload, s, {}, {}, true);
        store_be16(payload.data() + 16, 0);
        store_be16(payload.data() + 16,
                   ip::checksum_fold(ip::checksum_add(
                       v6::pseudo_header_sum(peer_ll, ll, v6::next::tcp,
                                             static_cast<std::uint32_t>(payload.size())),
                       payload)));
        if (seq_delta == 0)
          w.peer_next[port] += s.length();
        feed(ipv6(peer_ll, ll, v6::next::tcp, payload, 64), vouched);
        break;
      }
      case 6: { // the application sends a datagram of any size
        const auto to = (op & 0x40) ? far : (op & 0x20) ? io::ipv6_address::all_nodes() : peer_ll;
        if (lease out = lent(app_pool); !out.empty())
          send_datagram(udp, std::move(out), static_cast<std::uint32_t>(in.u16() % 2000), {to, 9});
        break;
      }
      default: { // time passes
        const std::uint16_t step = in.u16();
        clock.t = clock.t + ((op & 0x40) ? time::seconds(step % 600) : time::milliseconds(step));
        break;
      }
      }
      st.poll();
    }

    a.stop.request_cancel();
    listener.close();
    udp.close();
    for (int i = 0; i < 4 && (a.live || st.connections_in_use()); ++i) {
      st.poll();
      clock.t = clock.t + time::seconds(600);
      st.poll();
    }
    if (a.live)
      __builtin_trap();
  }
  if (tx.available() != 48 || rx.available() != 48 || app_pool.available() != 48 ||
      reasm.available() != 48)
    __builtin_trap();
  return 0;
}
