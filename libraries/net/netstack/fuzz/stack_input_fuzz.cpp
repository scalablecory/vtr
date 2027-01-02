// Everything the wire can send the native stack: the input is a program of frames and time
// steps. Frames are raw Ethernet, ARP, IPv4 with any protocol, fragment fields and options,
// UDP and ICMP with valid checksums, and TCP segments to a listening server whose sequence
// and acknowledgment numbers track the connection (so handshakes complete and data flows),
// optionally marked as checksum-verified by the device whatever their checksum. An
// application accepts connections, reads and answers. The stack must not crash; after
// cancelling the application and running out the timers, every buffer is back in its pool.
#include <cstdint>
#include <cstring>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/ethernet/ethernet.hpp>
#include <vtr/ip/ipv4.hpp>
#include <vtr/net/stack.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/tcp/tcp.hpp>
#include <vtr/udp/udp.hpp>

using namespace vtr;

namespace {

// A buffer, or an empty lease when the pool has none left.
lease lent(buffer_pool& pool) { return pool.available() != 0 ? pool.try_acquire() : lease{}; }

constexpr io::ipv4_address addr(std::uint8_t last) { return io::ipv4_address{(10u << 24) | last}; }
const io::mac_address our_mac{{0x02, 0, 0, 0, 0, 0x02}};
const io::mac_address peer_mac{{0x02, 0, 0, 0, 0, 0x99}};
constexpr std::uint16_t peer_ports = 4;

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
    if (b.size() < 54 || load_be16(b.data() + 12) != ethernet::type_ipv4 ||
        std::to_integer<std::uint8_t>(b[23]) != ip::proto::tcp)
      return {};
    const std::size_t ihl = (std::to_integer<std::size_t>(b[14]) & 0xf) * 4;
    if (b.size() < 14 + ihl + 20)
      return {};
    const auto* t = b.data() + 14 + ihl;
    const std::uint16_t dport = load_be16(t + 2);
    if (dport < 40000 || dport >= 40000 + peer_ports)
      return {};
    const std::size_t doff = (std::to_integer<std::size_t>(t[12]) >> 4) * 4;
    const std::size_t total = load_be16(b.data() + 16);
    const std::size_t payload = total > ihl + doff ? total - ihl - doff : 0;
    const auto fl = std::to_integer<std::uint8_t>(t[13]);
    w->server_next[dport - 40000] = load_be32(t + 4) + static_cast<std::uint32_t>(payload) +
                                    ((fl & tcp::flag::syn) ? 1u : 0u) +
                                    ((fl & tcp::flag::fin) ? 1u : 0u);
    return {};
  }
};

// The application: accept, read, answer something, close on end of stream or on a byte
// that says so.
struct app {
  net::stack* st;
  buffer_pool* pool;
  io::cancel_source stop;
  int live = 0;
};

// The stream's thrown failures are the wire's doing (a reset, a write after 'S' shut the
// stream): the connection ends; any other kind escapes and traps.
task<void> serve(app& a, net::tcp_stream s) {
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
      else if (first == 'U')
        s.mark_urgent();
      // Answer with what was read, several times over for 'W' (fills the send ring).
      for (int i = 0; i < (first == 'W' ? 8 : 1); ++i) {
        lease out = lent(*a.pool);
        if (out.empty())
          break;
        const auto n = static_cast<std::uint32_t>(r.buffer.size());
        std::memcpy(out.append(n).data(), r.buffer.bytes().data(), n);
        auto w = co_await s.write(std::move(out), a.stop.token());
        if (!w.status)
          break;
      }
    }
  } catch (const vtr::connection_failure&) {
  } catch (const vtr::state_conflict&) {
  }
  s.close();
  --a.live;
}

task<void> accept_loop(app& a, net::tcp_listener& l) {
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

task<void> udp_sink(app& a, net::udp_socket& s) {
  ++a.live;
  try {
    for (;;) {
      auto r = co_await s.receive_from(lent(*a.pool), a.stop.token());
      if (!r.status)
        break;
    }
  } catch (const vtr::state_conflict&) { // the shutdown closed the socket under the receive
  }
  --a.live;
}

std::vector<std::byte> ipv4(std::uint8_t proto, std::span<const std::byte> payload,
                            std::uint16_t id = 1, std::uint16_t frag = 0,
                            std::span<const std::byte> options = {},
                            io::ipv4_address dst = addr(2)) {
  const std::size_t hl = 20 + (options.size() & ~std::size_t{3});
  std::vector<std::byte> f(14 + hl + payload.size());
  ethernet::write(f, {our_mac, peer_mac, ethernet::type_ipv4});
  auto ipb = std::span(f).subspan(14);
  ipb[0] = std::byte(static_cast<std::uint8_t>(0x40 | (hl / 4)));
  store_be16(ipb.data() + 2, static_cast<std::uint16_t>(hl + payload.size()));
  store_be16(ipb.data() + 4, id);
  store_be16(ipb.data() + 6, frag);
  ipb[8] = std::byte{64};
  ipb[9] = std::byte{proto};
  store_be32(ipb.data() + 12, addr(99).value);
  store_be32(ipb.data() + 16, dst.value);
  if (hl > 20)
    std::memcpy(ipb.data() + 20, options.data(), hl - 20);
  store_be16(ipb.data() + 10, ip::checksum(ipb.first(hl)));
  if (!payload.empty())
    std::memcpy(ipb.data() + hl, payload.data(), payload.size());
  return f;
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  input in{data, size};
  manual_clock clock;
  fixed_buffer_pool<2048, 48> tx, rx, app_pool, reasm;
  net::stack_config cfg{.secret = random::key{1, 2}};
  cfg.mac = our_mac;
  cfg.ip = {addr(2), 24, addr(1)};
  cfg.tcp_rx_buffer = 4096;
  cfg.tcp_tx_buffer = 4096;
  paged_buffer_pool<> tcp_rx(cfg.tcp_rx_buffer), tcp_tx(cfg.tcp_tx_buffer);
  wire w;
  {
    net::protocol_stack<> st(cfg, {}, time::clock_ref(clock), tx, {tcp_rx, tcp_tx});
    io::packet_capabilities caps;
    caps.tx_checksum_offload = (in.u8() & 1) != 0;
    st.attach(&wire::transmit, &w, caps);
    st.enable_reassembly(reasm);
    (void)st.join_group(io::ipv4_address{(224u << 24) | 251});
    auto listener = st.tcp_listen(80);
    auto udp = st.udp_bind(5353);
    app a{&st, &app_pool, {}, 0};
    start_detached(accept_loop(a, listener));
    start_detached(udp_sink(a, udp));

    auto feed = [&](std::span<const std::byte> f, bool vouched) {
      lease l = lent(rx);
      if (f.empty() || l.empty() || f.size() > l.tailroom())
        return;
      std::memcpy(l.append(static_cast<std::uint32_t>(f.size())).data(), f.data(), f.size());
      st.input(std::move(l), vouched);
    };
    // The peer's MAC, so replies leave.
    {
      std::vector<std::byte> arp(60);
      ethernet::write(arp, {our_mac, peer_mac, ethernet::type_arp});
      ethernet::write_arp(std::span(arp).subspan(14),
                          {ethernet::arp_op::reply, peer_mac, addr(99), our_mac, addr(2)});
      feed(arp, false);
    }

    std::vector<std::byte> payload;
    while (in.n) {
      const std::uint8_t op = in.u8();
      const bool vouched = (op & 0x80) != 0;
      switch (op & 7) {
      case 0: { // raw frame, our MAC or anything
        const std::size_t len = in.u16() % 1515;
        auto b = in.bytes(len);
        std::vector<std::byte> f(b.begin(), b.end());
        if (f.size() >= 6 && (op & 0x40))
          std::memcpy(f.data(), our_mac.bytes.data(), 6);
        feed(f, vouched);
        break;
      }
      case 1: { // ARP
        std::vector<std::byte> arp(60);
        ethernet::write(
            arp, {(op & 0x40) ? our_mac : io::mac_address{{0xff, 0xff, 0xff, 0xff, 0xff, 0xff}},
                  peer_mac, ethernet::type_arp});
        const auto sender = io::ipv4_address{(10u << 24) | in.u8()};
        const auto target = io::ipv4_address{(10u << 24) | in.u8()};
        ethernet::write_arp(std::span(arp).subspan(14),
                            {(op & 0x20) ? ethernet::arp_op::reply : ethernet::arp_op::request,
                             peer_mac, sender, our_mac, target});
        auto junk = in.bytes(op & 0x10 ? 4 : 0); // a few corrupted bytes
        for (std::size_t i = 0; i < junk.size(); ++i)
          arp[14 + (std::to_integer<std::size_t>(junk[i]) % 28)] ^= std::byte{0x5a};
        feed(arp, vouched);
        break;
      }
      case 2: { // IPv4: any protocol, fragment fields, options
        const std::uint8_t proto = in.u8();
        const std::uint16_t id = in.u16();
        const std::uint16_t frag = in.u16();
        auto opts = in.bytes(in.u8() % 41);
        auto b = in.bytes(in.u16() % 1480);
        feed(ipv4(proto, b, id, frag, opts), vouched);
        break;
      }
      case 3: { // UDP with a valid checksum, to a few ports, multicast or not
        static constexpr std::uint16_t ports[] = {5353, 53, 67, 68, 7, 80};
        const std::uint16_t dport = ports[in.u8() % 6];
        auto b = in.bytes(in.u16() % 1400);
        payload.assign(udp::header_size + b.size(), std::byte{});
        if (!b.empty())
          std::memcpy(payload.data() + udp::header_size, b.data(), b.size());
        const auto dst = (op & 0x40) ? io::ipv4_address{(224u << 24) | 251} : addr(2);
        udp::finish(payload, 5353, dport, addr(99), dst);
        feed(ipv4(ip::proto::udp, payload, in.u16(), 0, {}, dst), vouched);
        break;
      }
      case 4: { // ICMP with a valid checksum (echo, errors quoting anything, IGMP-ish)
        auto b = in.bytes(in.u16() % 600);
        payload.assign(b.begin(), b.end());
        if (payload.size() < 8)
          payload.resize(8);
        payload[2] = payload[3] = std::byte{};
        store_be16(payload.data() + 2, ip::checksum(payload));
        feed(ipv4((op & 0x40) ? ip::proto::igmp : ip::proto::icmp, payload), vouched);
        break;
      }
      case 5:
      case 6: { // TCP to the server, numbers tracking the connection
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
        s.urgent = (flags & tcp::flag::urg) ? in.u16() : 0;
        if (flags & tcp::flag::syn) {
          s.mss = in.u16();
          const auto ws = in.u8();
          s.wscale = ws < 20 ? static_cast<std::int8_t>(ws) : -1;
          if (!(flags & tcp::flag::ack))
            w.peer_next[port] = in.u32(); // a fresh connection: a new ISN
          s.sequence = tcp::seq{w.peer_next[port]};
        }
        auto b = in.bytes(in.u16() % 1460);
        const std::size_t hl = tcp::header_length(s);
        payload.assign(hl + b.size(), std::byte{});
        if (!b.empty())
          std::memcpy(payload.data() + hl, b.data(), b.size());
        s.payload = std::span<const std::byte>(payload).subspan(hl);
        tcp::write(payload, s, addr(99), addr(2));
        if (seq_delta == 0)
          w.peer_next[port] += s.length();
        if ((op & 7) == 6 && payload.size() > 20) // a corrupted copy too
          payload[20 % payload.size()] ^= std::byte{0x40};
        feed(ipv4(ip::proto::tcp, payload, in.u16()), vouched);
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

    // Shut the application down, then let every connection time out.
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
  // Every buffer is back: frames sent and received, the application's, reassembly's.
  if (tx.available() != 48 || rx.available() != 48 || app_pool.available() != 48 ||
      reasm.available() != 48)
    __builtin_trap();
  return 0;
}
