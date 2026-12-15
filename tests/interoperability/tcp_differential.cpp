// Differential TCP test (phase 6c): the same segments go to Linux's TCP, through a TAP
// device, and to the native stack, on the simulator's segment. What each answers is
// reduced to an observation (flags, sequence numbers relative to the initial ones, payload
// length, SYN options) and the two must match, scenario by scenario. Both targets run the
// same application: accept, read to EOF, close.
//
// Runs inside a network namespace where vtrtap0 is up with 10.0.0.1/24 (the ctest entry
// uses tools/netns/run_in_netns.py). The test plays 10.0.0.2.
#include <vtr/net/testing/sim_network.hpp>

#include <vtr/core/failure.hpp>
#include <vtr/ethernet/ethernet.hpp>
#include <vtr/io/testing/thrown.hpp>
#include <vtr/ip/icmp6.hpp>
#include <vtr/ip/ipv4.hpp>
#include <vtr/ip/ipv6.hpp>
#include <vtr/tcp/tcp.hpp>
#include <vtr/testing/testing.hpp>

#include <arpa/inet.h>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <linux/if.h>
#include <linux/if_tun.h>
#include <netinet/in.h>
#include <poll.h>
#include <string>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>
#include <vector>

using namespace vtr;
using namespace vtr::time;
namespace nt = vtr::net::testing;
namespace v6 = vtr::ip::v6;
namespace icmp6 = vtr::ip::icmp6;

namespace {
const io::ipv4_address target_ip = io::ipv4_address::from_octets(10, 0, 0, 1),
                       peer_ip = io::ipv4_address::from_octets(10, 0, 0, 2);
// Over IPv6 (phase 9): the same scenarios between these addresses.
const io::ipv6_address target_ip6 = io::ipv6_address::from_groups(0xfd00, 0, 0, 0, 0, 0, 0, 1),
                       peer_ip6 = io::ipv6_address::from_groups(0xfd00, 0, 0, 0, 0, 0, 0, 2);
const io::mac_address peer_mac{{0x02, 0, 0, 0, 0, 0x99}};
// On `greeting_port` the application first writes "hello", then reads to EOF and closes.
constexpr std::uint16_t listen_port = 8080, greeting_port = 8081, closed_port = 9;
using frame = std::vector<std::byte>;

// A TCP implementation reached through Ethernet frames.
class target {
public:
  virtual ~target() = default;
  virtual void send(const frame& f) = 0;
  // What went wrong outside the scenario's segments (a capture that ended on a thrown
  // failure, frames the target's port refused), as lines the observation ends with, so
  // the comparison fails and names it; empty when nothing did.
  virtual std::string trouble() const { return {}; }
  // The frames the target sent in the next `d` (its ARP requests for the peer answered).
  std::vector<frame> wait(duration d) {
    std::vector<frame> out;
    // In slices, so an ARP request is answered while the frame it holds back can still
    // arrive in this window.
    for (duration left = d; left > duration{}; left = left - milliseconds(10))
      take(collect(std::min(left, milliseconds(10))), out);
    return out;
  }
  io::mac_address mac{};
  bool v6 = false; // the scenario runs over IPv6

protected:
  virtual std::vector<frame> collect(duration d) = 0;

private:
  // A Neighbor Advertisement for the peer's address, answering a solicitation for it.
  void answer_ns(const frame& f, io::mac_address to) {
    auto p = v6::parse(std::span(f).subspan(ethernet::header_size));
    if (!p || p->h.next_header != v6::next::icmp6 || p->payload.empty() ||
        std::to_integer<std::uint8_t>(p->payload[0]) != icmp6::type::neighbor_solicitation)
      return;
    auto ns = icmp6::nd::parse_ns(p->h, p->payload);
    if (!ns || ns->target != peer_ip6 || p->h.source.is_any())
      return;
    std::byte msg[32];
    const std::size_t n = icmp6::nd::write_na(msg, peer_ip6, true, true, peer_mac);
    icmp6::seal(peer_ip6, p->h.source, std::span(msg, n));
    frame r(ethernet::header_size + v6::header_size + n);
    ethernet::write(r, {to, peer_mac, ethernet::type_ipv6});
    v6::header h;
    h.payload_length = static_cast<std::uint16_t>(n);
    h.next_header = v6::next::icmp6;
    h.hop_limit = 255;
    h.source = peer_ip6;
    h.destination = p->h.source;
    v6::write(std::span(r).subspan(ethernet::header_size), h);
    std::memcpy(r.data() + ethernet::header_size + v6::header_size, msg, n);
    send(r);
  }
  void take(std::vector<frame> got, std::vector<frame>& out) {
    for (auto& f : got) {
      auto e = ethernet::parse(f);
      if (!e)
        continue;
      if (e->type == ethernet::type_ipv6) {
        answer_ns(f, e->source);
        out.push_back(std::move(f));
        continue;
      }
      if (e->type == ethernet::type_arp) {
        auto a = ethernet::parse_arp(std::span(f).subspan(ethernet::header_size));
        if (a && a->op == ethernet::arp_op::request && a->target_ip == peer_ip) {
          frame r(ethernet::header_size + ethernet::arp_size);
          ethernet::write(r, {a->sender_mac, peer_mac, ethernet::type_arp});
          ethernet::write_arp(
              std::span(r).subspan(ethernet::header_size),
              {ethernet::arp_op::reply, peer_mac, peer_ip, a->sender_mac, a->sender_ip});
          send(r);
        }
        continue;
      }
      if (e->type == ethernet::type_ipv4)
        out.push_back(std::move(f));
    }
  }
};

// Linux's TCP behind vtrtap0, with a listening socket the test services between frames.
class linux_target final : public target {
public:
  explicit linux_target(bool six) : tap_(tap()) {
    v6 = six;
    ifreq ifr{};
    std::strncpy(ifr.ifr_name, "vtrtap0", IFNAMSIZ - 1);
    const int s = ::socket(AF_INET, SOCK_DGRAM, 0);
    VTR_ASSERT(::ioctl(s, SIOCGIFHWADDR, &ifr) == 0);
    std::memcpy(mac.bytes.data(), ifr.ifr_hwaddr.sa_data, 6);
    ::close(s);
    listener_ = listen_on(listen_port, six);
    greeter_ = listen_on(greeting_port, six);
  }
  ~linux_target() override {
    for (int c : conns_)
      ::close(c);
    ::close(listener_);
    ::close(greeter_);
  }
  void send(const frame& f) override { VTR_ASSERT(::write(tap_, f.data(), f.size()) > 0); }

protected:
  std::vector<frame> collect(duration d) override {
    std::vector<frame> out;
    const auto end = std::chrono::steady_clock::now() + std::chrono::nanoseconds(d.ns);
    for (;;) {
      serve();
      std::byte buf[2048];
      for (ssize_t n; (n = ::read(tap_, buf, sizeof buf)) > 0;)
        out.emplace_back(buf, buf + n);
      const auto now = std::chrono::steady_clock::now();
      if (now >= end)
        return out;
      pollfd p{tap_, POLLIN, 0};
      ::poll(&p, 1, 2); // a short wait: the application is serviced between frames
    }
  }

private:
  // The TAP is opened once for the whole run: opening it raises carrier, and the kernel
  // starts transmitting on the device only when its link-watch work has run (until then
  // its frames are dropped), which a loaded machine can delay. So wait for IFF_RUNNING.
  static int tap() {
    static const int fd = [] {
      const int t = ::open("/dev/net/tun", O_RDWR | O_NONBLOCK);
      VTR_ASSERT(t >= 0);
      ifreq ifr{};
      ifr.ifr_flags = IFF_TAP | IFF_NO_PI;
      std::strncpy(ifr.ifr_name, "vtrtap0", IFNAMSIZ - 1);
      VTR_ASSERT(::ioctl(t, TUNSETIFF, &ifr) == 0);
      const int s = ::socket(AF_INET, SOCK_DGRAM, 0);
      for (int i = 0; i < 500; ++i) { // up to 5 s
        VTR_ASSERT(::ioctl(s, SIOCGIFFLAGS, &ifr) == 0);
        if (ifr.ifr_flags & IFF_RUNNING)
          break;
        ::usleep(10'000);
      }
      VTR_ASSERT(ifr.ifr_flags & IFF_RUNNING);
      ::close(s);
      ::usleep(50'000); // the queue is activated just after the operating state is set
      return t;
    }();
    return fd;
  }
  static int listen_on(std::uint16_t port, bool six) {
    const int l = ::socket(six ? AF_INET6 : AF_INET, SOCK_STREAM | SOCK_NONBLOCK, 0);
    const int one = 1;
    ::setsockopt(l, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    if (six) {
      ::setsockopt(l, IPPROTO_IPV6, IPV6_V6ONLY, &one, sizeof one);
      sockaddr_in6 a{};
      a.sin6_family = AF_INET6;
      a.sin6_port = htons(port);
      std::memcpy(&a.sin6_addr, target_ip6.bytes.data(), 16);
      VTR_ASSERT(::bind(l, reinterpret_cast<sockaddr*>(&a), sizeof a) == 0);
    } else {
      sockaddr_in a{};
      a.sin_family = AF_INET;
      a.sin_port = htons(port);
      a.sin_addr.s_addr = htonl(target_ip.value);
      VTR_ASSERT(::bind(l, reinterpret_cast<sockaddr*>(&a), sizeof a) == 0);
    }
    VTR_ASSERT(::listen(l, 16) == 0);
    return l;
  }
  // The application: accept, read to EOF (or an error), close.
  void serve() {
    for (int c; (c = ::accept4(listener_, nullptr, nullptr, SOCK_NONBLOCK)) >= 0;)
      conns_.push_back(c);
    for (int c; (c = ::accept4(greeter_, nullptr, nullptr, SOCK_NONBLOCK)) >= 0;) {
      VTR_ASSERT(::send(c, "hello", 5, 0) == 5);
      conns_.push_back(c);
    }
    for (std::size_t i = 0; i < conns_.size();) {
      char b[4096];
      const ssize_t n = ::recv(conns_[i], b, sizeof b, 0);
      if (n > 0 || (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))) {
        ++i;
        continue;
      }
      ::close(conns_[i]);
      conns_.erase(conns_.begin() + static_cast<std::ptrdiff_t>(i));
    }
  }
  int tap_ = -1, listener_ = -1, greeter_ = -1;
  std::vector<int> conns_;
};

// The native stack at 10.0.0.1 on a simulated segment, running the same application.
using frame_pool = fixed_buffer_pool<2048, 64>;
// The peer port's frames into `out`. A receive that throws ends the capture with its kind
// and code in `failed`, which the scenario's observation then carries (native_target).
task<void> capture(sim::packet_port& p, frame_pool& pool, std::vector<frame>* out,
                   io::testing::caught* failed, io::cancel_token t) {
  for (;;) {
    io::completion<std::size_t> c{std::unexpected(io::error::canceled), {}};
    try {
      c = co_await p.receive(pool.try_acquire(), t);
    } catch (const vtr::failure& e) {
      *failed = {io::testing::kind_of(e), e.code()};
    }
    if (!c.status)
      co_return;
    auto b = c.buffer.bytes();
    out->emplace_back(b.begin(), b.end());
  }
}
template <class Stream>
task<void> serve_one(Stream s, frame_pool& pool, bool greet, io::cancel_token t) {
  try {
    if (greet) {
      auto l = pool.try_acquire();
      std::memcpy(l.append(5).data(), "hello", 5);
      auto w = co_await s.write(std::move(l), t);
      VTR_ASSERT(w.status.has_value());
    }
    for (;;) {
      auto c = co_await s.read(pool.try_acquire(), t);
      if (!c.status || *c.status == 0)
        break;
    }
  } catch (const vtr::connection_failure&) { // the scenario's peer reset the connection
  }
  s.close();
}
template <class Listener>
task<void> serve(Listener& l, exec::executor& ex, frame_pool& pool, bool greet,
                 io::cancel_token t) {
  for (;;) {
    auto s = co_await l.accept(t);
    if (!s)
      co_return;
    ex.spawn(serve_one(std::move(*s), pool, greet, t));
  }
}

constexpr net::stack_limits v6_limits = [] {
  net::stack_limits l;
  l.ipv6_addresses = 4;
  l.ipv6_neighbors = 4;
  return l;
}();

// Over IPv6 (`Six`), fd00::1 is a static address (its DAD done before the scenario).
template <bool Six>
class native_target final : public target {
public:
  native_target() : port_(n_.seg, peer_mac) {
    v6 = Six;
    n_.add_host(1);
    mac = io::mac_address{{0x02, 0, 0, 0, 0, 1}};
    auto& st = n_.hosts[0]->net;
    if constexpr (Six) {
      VTR_ASSERT(st.add_ipv6_address(target_ip6, 64));
      (void)collect(seconds(3)); // DAD
      VTR_ASSERT(st.ipv6_source_for(peer_ip6) == target_ip6);
    }
    listener_ = listen(st, listen_port);
    greeter_ = listen(st, greeting_port);
    n_.ex.spawn(capture(port_, pool_, &got_, &capture_failed_, stop_.token()));
    n_.ex.spawn(serve(listener_, n_.ex, app_pool_, false, stop_.token()));
    n_.ex.spawn(serve(greeter_, n_.ex, app_pool_, true, stop_.token()));
  }
  ~native_target() override {
    stop_.request_cancel();
    listener_.close();
    greeter_.close();
    (void)collect(seconds(1));
  }
  void send(const frame& f) override {
    auto l = pool_.try_acquire();
    std::memcpy(l.append(static_cast<std::uint32_t>(f.size())).data(), f.data(), f.size());
    try {
      (void)port_.try_transmit(std::move(l));
    } catch (const vtr::failure&) { // refused or failed: the frame is dropped
      ++dropped_;
    }
  }
  std::string trouble() const override {
    std::string r;
    char b[96];
    if (capture_failed_.kind != io::testing::thrown::none) {
      std::snprintf(b, sizeof b, "the capture ended: %s (errc %d)\n",
                    io::testing::name_of(capture_failed_.kind),
                    static_cast<int>(capture_failed_.code));
      r += b;
    }
    if (dropped_ != 0) {
      std::snprintf(b, sizeof b, "the port refused %u frames\n", dropped_);
      r += b;
    }
    return r;
  }
  // The peer's port fails (sim::packet_port::fail()), for the test of the above.
  void fail_port() noexcept { port_.fail(); }

protected:
  std::vector<frame> collect(duration d) override {
    const instant end = n_.w.now() + d;
    (void)n_.run_until([&] { return n_.w.now() >= end; }, d);
    while (n_.w.now() < end) // nothing due before `end`: let the time pass
      n_.w.wait(end);
    return std::exchange(got_, {});
  }

private:
  static auto listen(net::stack& st, std::uint16_t port) {
    if constexpr (Six)
      return st.tcp6_listen(port);
    else
      return st.tcp_listen(port);
  }
  std::conditional_t<Six, nt::basic_sim_network<v6_limits>, nt::sim_network> n_{1};
  sim::packet_port port_;
  frame_pool pool_, app_pool_;
  std::vector<frame> got_;
  io::testing::caught capture_failed_; // set by capture() when a receive threw
  unsigned dropped_ = 0;               // frames send() caught a throw for
  std::conditional_t<Six, net::tcp6_listener, net::tcp_listener> listener_, greeter_;
  io::cancel_source stop_;
};

// One connection from the peer's side: builds its segments and describes the target's.
struct session {
  session(target& tg, std::uint16_t port) : t(tg), sport(port) {}
  target& t;
  std::uint16_t sport;
  std::uint16_t dport = listen_port;
  std::uint32_t iss = 1'000'000;
  std::uint32_t snd = iss; // our next sequence number
  std::uint32_t irs = 0;   // the target's initial sequence number, once seen
  bool have_irs = false;
  std::string text;
  // The extended feature set: what this peer offers on its SYN and puts on its segments.
  bool ts = false;      // timestamps (RFC 7323) on every segment, TSval `tsval`
  bool sack_ok = false; // SACK-permitted on the SYN (RFC 2018)
  bool ecn = false;     // an ECN-setup SYN, ECE and CWR (RFC 3168 6.1.1)
  static constexpr std::uint32_t ts_base = 5000;
  std::uint32_t tsval = ts_base;
  std::uint32_t their_ts = 0; // the target's latest TSval, echoed
  std::uint8_t ip_ecn = 0;    // the IP ECN field of what this peer sends

  void send(std::uint8_t flags, std::uint32_t sequence, std::uint32_t ack, std::size_t len = 0) {
    tcp::segment s;
    s.source_port = sport;
    s.destination_port = dport;
    s.flags = flags;
    s.sequence = tcp::seq{sequence};
    s.acknowledgment = tcp::seq{ack};
    s.window = 65535;
    if (flags & tcp::flag::syn) {
      s.mss = 1460;
      s.wscale = 7;
      s.sack_permitted = sack_ok;
      if (ecn && !(flags & tcp::flag::ack))
        s.flags |= tcp::flag::ece | tcp::flag::cwr;
    }
    if (ts) {
      s.has_ts = true;
      s.tsval = tsval;
      s.tsecr = (flags & tcp::flag::ack) ? their_ts : 0;
    }
    const std::size_t th = tcp::header_length(s);
    if (t.v6) {
      frame f(ethernet::header_size + v6::header_size + th + len, std::byte{'x'});
      ethernet::write(f, {t.mac, peer_mac, ethernet::type_ipv6});
      v6::header h;
      h.payload_length = static_cast<std::uint16_t>(th + len);
      h.next_header = v6::next::tcp;
      h.traffic_class = ip_ecn;
      h.source = peer_ip6;
      h.destination = target_ip6;
      v6::write(std::span(f).subspan(ethernet::header_size), h);
      auto seg = std::span(f).subspan(ethernet::header_size + v6::header_size);
      tcp::write(seg, s, {}, {}, true);
      store_be16(seg.data() + 16, 0);
      store_be16(seg.data() + 16, ip::checksum_fold(ip::checksum_add(
                                      v6::pseudo_header_sum(peer_ip6, target_ip6, v6::next::tcp,
                                                            static_cast<std::uint32_t>(seg.size())),
                                      seg)));
      t.send(f);
      return;
    }
    frame f(ethernet::header_size + 20 + th + len, std::byte{'x'});
    ethernet::write(f, {t.mac, peer_mac, ethernet::type_ipv4});
    ip::header h;
    h.total_length = static_cast<std::uint16_t>(20 + th + len);
    h.protocol = ip::proto::tcp;
    h.dont_fragment = true;
    h.tos = ip_ecn;
    h.source = peer_ip;
    h.destination = target_ip;
    ip::write(std::span(f).subspan(ethernet::header_size), h);
    tcp::write(std::span(f).subspan(ethernet::header_size + 20), s, peer_ip, target_ip);
    t.send(f);
  }
  // A segment the target sent to the peer (either family, its checksum good), and the IP
  // header's ECN field.
  struct seen {
    tcp::segment s;
    unsigned ecn;
  };
  std::optional<seen> parse(const frame& f) const {
    const auto body = std::span(f).subspan(ethernet::header_size);
    if (t.v6) {
      auto p = v6::parse(body);
      if (!p || p->h.next_header != v6::next::tcp || p->h.destination != peer_ip6 ||
          ip::checksum_fold(
              ip::checksum_add(v6::pseudo_header_sum(p->h.source, p->h.destination, v6::next::tcp,
                                                     static_cast<std::uint32_t>(p->payload.size())),
                               p->payload)) != 0)
        return std::nullopt;
      auto s = tcp::parse(p->payload, {}, {}, false);
      if (!s)
        return std::nullopt;
      return seen{*s, p->h.traffic_class & 3u};
    }
    auto p = ip::parse(body, true);
    if (!p || p->h.protocol != ip::proto::tcp || p->h.destination != peer_ip)
      return std::nullopt;
    auto s = tcp::parse(p->payload, p->h.source, p->h.destination, true);
    if (!s)
      return std::nullopt;
    return seen{*s, p->h.tos & 3u};
  }
  // Records what the target sends to this connection over `d`, one line per segment.
  void observe(const char* step, duration d = milliseconds(300)) {
    text += step;
    text += ":";
    std::vector<std::string> lines;
    const auto frames = t.wait(d);
    for (auto& f : frames) {
      auto g = parse(f);
      if (!g || g->s.destination_port != sport)
        continue;
      const tcp::segment* s = &g->s;
      if (s->has(tcp::flag::syn) && !have_irs) {
        irs = s->sequence.v;
        have_irs = true;
      }
      if (s->has_ts)
        their_ts = s->tsval;
      const std::string line = describe(*s, g->ecn);
      // Known difference: Linux delays its ACK of a FIN, so the application's close carries
      // it on the FIN-ACK; the native stack acknowledges the FIN at once. Both are allowed
      // (RFC 1122 4.2.3.2): a pure ACK followed by a FIN-ACK with the same numbers counts
      // as the FIN-ACK alone.
      if (!lines.empty() && lines.back().starts_with("A ") && line.starts_with("FA ") &&
          lines.back() == line.substr(1))
        lines.pop_back();
      lines.push_back(line);
    }
    for (auto& l : lines)
      text += " [" + l + "]";
    if (lines.empty())
      text += " nothing";
    text += "\n";
  }
  std::string describe(const tcp::segment& s, unsigned ip_ecn_field) const {
    std::string r;
    for (auto [f, c] : {std::pair{tcp::flag::syn, 'S'},
                        {tcp::flag::fin, 'F'},
                        {tcp::flag::rst, 'R'},
                        {tcp::flag::ack, 'A'},
                        {tcp::flag::ece, 'E'},
                        {tcp::flag::cwr, 'C'}})
      if (s.has(f))
        r += c;
    char b[96];
    if (have_irs)
      std::snprintf(b, sizeof b, " seq+%d", static_cast<int>(s.sequence.v - irs));
    else
      std::snprintf(b, sizeof b, " seq=%u", s.sequence.v);
    r += b;
    if (s.has(tcp::flag::ack)) {
      std::snprintf(b, sizeof b, " ack+%d", static_cast<int>(s.acknowledgment.v - iss));
      r += b;
    }
    if (!s.payload.empty())
      r += " len=" + std::to_string(s.payload.size());
    if (s.mss)
      r += " mss";
    if (s.wscale >= 0)
      r += " ws";
    if (s.sack_permitted)
      r += " sackok";
    if (s.has_ts) { // the TSval is the target's own; which of ours it echoes is compared
      std::snprintf(b, sizeof b, " ts ecr+%d", static_cast<int>(s.tsecr - ts_base));
      r += s.tsecr == 0 ? std::string(" ts ecr=0") : std::string(b);
    }
    for (unsigned i = 0; i < s.sack_count; ++i) {
      std::snprintf(b, sizeof b, " sack[%d,%d)", static_cast<int>(s.sack[i].begin.v - iss),
                    static_cast<int>(s.sack[i].end.v - iss));
      r += b;
    }
    if (ip_ecn_field != 0)
      r += ip_ecn_field == 3 ? " ce" : ip_ecn_field == 2 ? " ect0" : " ect1";
    return r;
  }
  std::uint32_t rcv() const { return irs + 1; }
  // SYN, SYN-ACK, ACK: established, with nothing recorded.
  void establish() {
    send(tcp::flag::syn, iss, 0);
    const auto frames = t.wait(milliseconds(200));
    for (auto& f : frames) {
      auto g = parse(f);
      const tcp::segment* s = g ? &g->s : nullptr;
      if (s && s->destination_port == sport && s->has(tcp::flag::syn)) {
        irs = s->sequence.v;
        have_irs = true;
        if (s->has_ts)
          their_ts = s->tsval;
      }
    }
    VTR_ASSERT(have_irs);
    snd = iss + 1;
    send(tcp::flag::ack, snd, rcv());
    (void)t.wait(milliseconds(100));
  }
};

constexpr std::uint8_t SYN = tcp::flag::syn, ACK = tcp::flag::ack, RST = tcp::flag::rst,
                       FIN = tcp::flag::fin, PSH = tcp::flag::psh;

using scenario = void (*)(session&);

std::uint16_t next_port() {
  static std::uint16_t p = 40000;
  return p++;
}

// Runs `sc` against Linux and the native stack, each on a fresh connection, over IPv4 and
// then IPv6; true if they answered alike in both. Both observations are printed when they
// differ.
template <bool Six>
bool same_over(const char* name, scenario sc) {
  const std::uint16_t port = next_port();
  std::string lin, nat;
  {
    linux_target t(Six);
    session s{t, port};
    sc(s);
    lin = s.text + t.trouble();
  }
  {
    native_target<Six> t;
    session s{t, port};
    sc(s);
    nat = s.text + t.trouble();
  }
  if (lin != nat || std::getenv("SHOW"))
    std::fprintf(stderr, "  %s (%s)\n  linux:\n%s  native:\n%s", name, Six ? "IPv6" : "IPv4",
                 lin.c_str(), nat.c_str());
  return lin == nat;
}
bool same(const char* name, scenario sc) {
  const bool four = same_over<false>(name, sc);
  return same_over<true>(name, sc) && four;
}
} // namespace

TEST_CASE("tcp-diff: a SYN to a closed port is answered with RST-ACK") {
  CHECK(same("closed port", [](session& s) {
    s.dport = closed_port;
    s.send(SYN, s.iss, 0);
    s.observe("SYN");
  }));
}

TEST_CASE("tcp-diff: a SYN to a listener gets a SYN-ACK with MSS and window scale") {
  CHECK(same("handshake", [](session& s) {
    s.send(SYN, s.iss, 0);
    s.observe("SYN");
    s.send(ACK, s.iss + 1, s.rcv());
    s.observe("ACK");
  }));
}

TEST_CASE("tcp-diff: a repeated SYN before the handshake completes gets the SYN-ACK again") {
  CHECK(same("repeated SYN", [](session& s) {
    s.send(SYN, s.iss, 0);
    s.observe("SYN");
    s.send(SYN, s.iss, 0);
    s.observe("SYN again");
  }));
}

TEST_CASE("tcp-diff: an ACK with no connection is answered with RST at its ACK") {
  CHECK(same("stray ACK", [](session& s) {
    s.send(ACK, s.iss + 1, 12345);
    s.observe("ACK");
  }));
}

TEST_CASE("tcp-diff: in-order data is acknowledged") {
  CHECK(same("data", [](session& s) {
    s.establish();
    s.send(ACK | PSH, s.snd, s.rcv(), 100);
    s.observe("100 bytes");
  }));
}

TEST_CASE("tcp-diff: out-of-order data draws a duplicate ACK") {
  CHECK(same("out of order", [](session& s) {
    s.establish();
    s.send(ACK | PSH, s.snd + 100, s.rcv(), 100);
    s.observe("100 bytes after a hole");
  }));
}

TEST_CASE("tcp-diff: data received twice is acknowledged again") {
  CHECK(same("duplicate", [](session& s) {
    s.establish();
    s.send(ACK | PSH, s.snd, s.rcv(), 100);
    s.observe("100 bytes");
    s.send(ACK | PSH, s.snd, s.rcv(), 100);
    s.observe("the same again");
  }));
}

TEST_CASE("tcp-diff: data beyond the window is answered with an ACK") {
  CHECK(same("beyond window", [](session& s) {
    s.establish();
    s.send(ACK | PSH, s.snd + 1'000'000, s.rcv(), 10);
    s.observe("far ahead");
  }));
}

TEST_CASE("tcp-diff: a RST in the window but not exact draws a challenge ACK (RFC 5961)") {
  CHECK(same("inexact RST", [](session& s) {
    s.establish();
    s.send(RST, s.snd + 50, 0);
    s.observe("RST at +50");
    s.send(ACK | PSH, s.snd, s.rcv(), 10);
    s.observe("data after");
  }));
}

TEST_CASE("tcp-diff: an exact RST ends the connection; later data draws a RST") {
  CHECK(same("exact RST", [](session& s) {
    s.establish();
    s.send(RST, s.snd, 0);
    s.observe("RST");
    s.send(ACK | PSH, s.snd, s.rcv(), 10);
    s.observe("data after");
  }));
}

TEST_CASE("tcp-diff: a SYN on an established connection draws a challenge ACK (RFC 5961)") {
  CHECK(same("SYN when established", [](session& s) {
    s.establish();
    s.send(SYN, s.snd + 5000, 0);
    s.observe("SYN");
  }));
}

TEST_CASE("tcp-diff: an ACK of data never sent is answered with an ACK") {
  CHECK(same("ACK of unsent data", [](session& s) {
    s.establish();
    s.send(ACK, s.snd, s.rcv() + 1000);
    s.observe("ACK +1000");
    s.send(ACK | PSH, s.snd, s.rcv(), 10);
    s.observe("data after");
  }));
}

TEST_CASE("tcp-diff: a segment without ACK on an established connection is dropped") {
  CHECK(same("no ACK flag", [](session& s) {
    s.establish();
    s.send(PSH, s.snd, 0, 10);
    s.observe("data without ACK");
  }));
}

TEST_CASE("tcp-diff: the peer's FIN is acknowledged and the application's close sends FIN") {
  CHECK(same("FIN", [](session& s) {
    s.establish();
    s.send(FIN | ACK, s.snd, s.rcv());
    s.observe("FIN");
    s.send(ACK, s.snd + 1, s.rcv() + 1);
    s.observe("ACK of their FIN");
  }));
}

TEST_CASE("tcp-diff: the application's data is sent, and sent again until acknowledged") {
  CHECK(same("greeting", [](session& s) {
    s.dport = greeting_port;
    s.establish(); // "hello" goes out during the handshake's last wait, unacknowledged
    s.observe("next 100 ms", milliseconds(100));
    s.observe("next 1 s: one retransmission (RTO from the 200 ms handshake RTT)", seconds(1));
    s.send(ACK, s.snd, s.rcv() + 5);
    s.observe("ACK");
  }));
}

// The extended feature set (phase 9): timestamps, PAWS, SACK, ECN.

TEST_CASE("tcp-diff: a SYN offering timestamps and SACK gets them back on the SYN-ACK") {
  CHECK(same("SYN with timestamps and SACK", [](session& s) {
    s.ts = s.sack_ok = true;
    s.send(SYN, s.iss, 0);
    s.observe("SYN");
  }));
}

TEST_CASE("tcp-diff: timestamps are echoed, and a segment failing PAWS is acknowledged, not "
          "taken (RFC 7323 5.3)") {
  CHECK(same("timestamps and PAWS", [](session& s) {
    s.ts = true;
    s.establish();
    s.tsval = session::ts_base + 10;
    s.send(ACK | PSH, s.snd, s.rcv(), 10);
    s.snd += 10;
    s.observe("data, TSval +10");
    s.tsval = session::ts_base + 20;
    s.send(ACK | PSH, s.snd, s.rcv(), 10);
    s.snd += 10;
    s.observe("data, TSval +20");
    s.tsval = session::ts_base + 15; // older than the last: PAWS drops it
    s.send(ACK | PSH, s.snd, s.rcv(), 10);
    s.observe("data, TSval +15");
    s.tsval = session::ts_base + 30;
    s.send(ACK | PSH, s.snd, s.rcv(), 10);
    s.snd += 10;
    s.observe("the same data, TSval +30");
  }));
}

TEST_CASE("tcp-diff: an old duplicate failing PAWS draws a D-SACK of it, with SACK "
          "(RFC 2883 4.1.1)") {
  CHECK(same("PAWS and D-SACK", [](session& s) {
    s.ts = s.sack_ok = true;
    s.establish();
    s.tsval = session::ts_base + 20;
    s.send(ACK | PSH, s.snd, s.rcv(), 10);
    s.snd += 10;
    s.observe("data, TSval +20");
    s.tsval = session::ts_base + 10; // the same data as if from an earlier transmission
    s.send(ACK | PSH, s.snd - 10, s.rcv(), 10);
    s.observe("it again, TSval +10");
  }));
}

TEST_CASE("tcp-diff: out-of-order data with SACK draws duplicate ACKs naming the blocks, "
          "newest first") {
  CHECK(same("SACK blocks", [](session& s) {
    s.ts = s.sack_ok = true;
    s.establish();
    s.send(ACK | PSH, s.snd + 100, s.rcv(), 50);
    s.observe("data at +100");
    s.send(ACK | PSH, s.snd + 300, s.rcv(), 50);
    s.observe("data at +300");
    s.send(ACK | PSH, s.snd + 100, s.rcv(), 50);
    s.observe("data at +100 again (D-SACK territory)");
    s.send(ACK | PSH, s.snd, s.rcv(), 100);
    s.observe("the first hole filled");
  }));
}

TEST_CASE("tcp-diff: SACK blocks are not sent when the SYN did not offer SACK") {
  CHECK(same("no SACK", [](session& s) {
    s.ts = true;
    s.establish();
    s.send(ACK | PSH, s.snd + 100, s.rcv(), 50);
    s.observe("data at +100");
  }));
}

TEST_CASE("tcp-diff: an ECN-setup SYN gets an ECN-setup SYN-ACK (RFC 3168 6.1.1)") {
  CHECK(same("ECN setup", [](session& s) {
    s.ecn = true;
    s.send(SYN, s.iss, 0);
    s.observe("SYN with ECE and CWR");
  }));
}

TEST_CASE("tcp-diff: CE-marked data draws ECE on every ACK until CWR (RFC 3168 6.1.3)") {
  CHECK(same("CE", [](session& s) {
    s.ecn = true;
    s.establish();
    s.ip_ecn = 2; // ECT(0)
    s.send(ACK | PSH, s.snd, s.rcv(), 10);
    s.snd += 10;
    s.observe("ECT data");
    s.ip_ecn = 3; // CE
    s.send(ACK | PSH, s.snd, s.rcv(), 10);
    s.snd += 10;
    s.observe("CE data");
    s.ip_ecn = 2;
    s.send(ACK | PSH, s.snd, s.rcv(), 10);
    s.snd += 10;
    s.observe("ECT data after");
    s.send(ACK | PSH | tcp::flag::cwr, s.snd, s.rcv(), 10);
    s.snd += 10;
    s.observe("data with CWR");
  }));
}

TEST_CASE("tcp-diff: CE on a connection without ECN draws no ECE") {
  CHECK(same("CE without ECN", [](session& s) {
    s.establish();
    s.ip_ecn = 3;
    s.send(ACK | PSH, s.snd, s.rcv(), 10);
    s.observe("CE data");
  }));
}

TEST_CASE("tcp-diff: on an ECN connection data goes out ECT, its retransmission not "
          "(RFC 3168 6.1.5)") {
  CHECK(same("ECT data", [](session& s) {
    s.ecn = true;
    s.dport = greeting_port;
    s.send(SYN, s.iss, 0);
    s.observe("SYN", milliseconds(200));
    s.snd = s.iss + 1;
    s.send(ACK, s.snd, s.rcv());
    s.observe("ACK: the greeting", milliseconds(100));
    s.observe("next 1 s: its retransmission", seconds(1));
  }));
}

TEST_CASE("tcp-diff: data with FIN is acknowledged with the FIN, then closed") {
  CHECK(same("data and FIN", [](session& s) {
    s.establish();
    s.send(FIN | ACK | PSH, s.snd, s.rcv(), 50);
    s.observe("50 bytes and FIN");
  }));
}

TEST_CASE("tcp-diff: a failed native port ends the capture and names the failure") {
  native_target<false> t;
  CHECK_EQ(t.trouble(), std::string());
  t.fail_port();
  t.send(frame(60));
  (void)t.wait(milliseconds(20));
  CHECK_EQ(t.trouble(), std::string("the capture ended: io_failure (errc ") +
                            std::to_string(static_cast<int>(vtr::errc::io_failure)) +
                            ")\nthe port refused 1 frames\n");
}
