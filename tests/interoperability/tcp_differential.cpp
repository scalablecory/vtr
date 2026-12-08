// Differential TCP test (phase 6c): the same segments go to Linux's TCP, through a TAP
// device, and to the native stack, on the simulator's segment. What each answers is
// reduced to an observation (flags, sequence numbers relative to the initial ones, payload
// length, SYN options) and the two must match, scenario by scenario. Both targets run the
// same application: accept, read to EOF, close.
//
// Runs inside a network namespace where vtrtap0 is up with 10.0.0.1/24 (the ctest entry
// uses tools/netns/run_in_netns.py). The test plays 10.0.0.2.
#include "sim_network.hpp"

#include <vtr/ethernet/ethernet.hpp>
#include <vtr/ip/ipv4.hpp>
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

namespace {
const io::ipv4_address target_ip = io::ipv4_address::from_octets(10, 0, 0, 1),
                       peer_ip = io::ipv4_address::from_octets(10, 0, 0, 2);
const io::mac_address peer_mac{{0x02, 0, 0, 0, 0, 0x99}};
// On `greeting_port` the application first writes "hello", then reads to EOF and closes.
constexpr std::uint16_t listen_port = 8080, greeting_port = 8081, closed_port = 9;
using frame = std::vector<std::byte>;

// A TCP implementation reached through Ethernet frames.
class target {
public:
  virtual ~target() = default;
  virtual void send(const frame& f) = 0;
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

protected:
  virtual std::vector<frame> collect(duration d) = 0;

private:
  void take(std::vector<frame> got, std::vector<frame>& out) {
    for (auto& f : got) {
      auto e = ethernet::parse(f);
      if (!e)
        continue;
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
  linux_target() : tap_(tap()) {
    ifreq ifr{};
    std::strncpy(ifr.ifr_name, "vtrtap0", IFNAMSIZ - 1);
    const int s = ::socket(AF_INET, SOCK_DGRAM, 0);
    VTR_ASSERT(::ioctl(s, SIOCGIFHWADDR, &ifr) == 0);
    std::memcpy(mac.bytes.data(), ifr.ifr_hwaddr.sa_data, 6);
    ::close(s);
    listener_ = listen_on(listen_port);
    greeter_ = listen_on(greeting_port);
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
  static int listen_on(std::uint16_t port) {
    const int l = ::socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK, 0);
    const int one = 1;
    ::setsockopt(l, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    a.sin_addr.s_addr = htonl(target_ip.value);
    VTR_ASSERT(::bind(l, reinterpret_cast<sockaddr*>(&a), sizeof a) == 0);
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
task<void> capture(sim::packet_port& p, frame_pool& pool, std::vector<frame>* out,
                   io::cancel_token t) {
  for (;;) {
    auto c = co_await p.receive(pool.try_acquire(), t);
    if (!c.status)
      co_return;
    auto b = c.buffer.bytes();
    out->emplace_back(b.begin(), b.end());
  }
}
task<void> serve_one(net::tcp_stream s, frame_pool& pool, bool greet, io::cancel_token t) {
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
  s.close();
}
task<void> serve(net::tcp_listener& l, exec::executor& ex, frame_pool& pool, bool greet,
                 io::cancel_token t) {
  for (;;) {
    auto s = co_await l.accept(t);
    if (!s)
      co_return;
    ex.spawn(serve_one(std::move(*s), pool, greet, t));
  }
}

class native_target final : public target {
public:
  native_target() : port_(n_.seg, peer_mac) {
    n_.add_host(1);
    mac = io::mac_address{{0x02, 0, 0, 0, 0, 1}};
    auto l = n_.hosts[0]->net.tcp_listen(listen_port);
    auto g = n_.hosts[0]->net.tcp_listen(greeting_port);
    VTR_ASSERT(l.has_value() && g.has_value());
    listener_ = std::move(*l);
    greeter_ = std::move(*g);
    n_.ex.spawn(capture(port_, pool_, &got_, stop_.token()));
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
    (void)port_.try_transmit(std::move(l));
  }

protected:
  std::vector<frame> collect(duration d) override {
    const instant end = n_.w.now() + d;
    (void)n_.run_until([&] { return n_.w.now() >= end; }, d);
    while (n_.w.now() < end) // nothing due before `end`: let the time pass
      n_.w.wait(end);
    return std::exchange(got_, {});
  }

private:
  nt::sim_network n_{1};
  sim::packet_port port_;
  frame_pool pool_, app_pool_;
  std::vector<frame> got_;
  net::tcp_listener listener_, greeter_;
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
    }
    const std::size_t th = tcp::header_length(s);
    frame f(ethernet::header_size + 20 + th + len, std::byte{'x'});
    ethernet::write(f, {t.mac, peer_mac, ethernet::type_ipv4});
    ip::header h;
    h.total_length = static_cast<std::uint16_t>(20 + th + len);
    h.protocol = ip::proto::tcp;
    h.dont_fragment = true;
    h.source = peer_ip;
    h.destination = target_ip;
    ip::write(std::span(f).subspan(ethernet::header_size), h);
    tcp::write(std::span(f).subspan(ethernet::header_size + 20), s, peer_ip, target_ip);
    t.send(f);
  }
  // Records what the target sends to this connection over `d`, one line per segment.
  void observe(const char* step, duration d = milliseconds(300)) {
    text += step;
    text += ":";
    std::vector<std::string> lines;
    for (auto& f : t.wait(d)) {
      auto p = ip::parse(std::span(f).subspan(ethernet::header_size), true);
      if (!p || p->h.protocol != ip::proto::tcp || p->h.destination != peer_ip)
        continue;
      auto s = tcp::parse(p->payload, p->h.source, p->h.destination, true);
      if (!s || s->destination_port != sport)
        continue;
      if (s->has(tcp::flag::syn) && !have_irs) {
        irs = s->sequence.v;
        have_irs = true;
      }
      const std::string line = describe(*s);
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
  std::string describe(const tcp::segment& s) const {
    std::string r;
    for (auto [f, c] : {std::pair{tcp::flag::syn, 'S'},
                        {tcp::flag::fin, 'F'},
                        {tcp::flag::rst, 'R'},
                        {tcp::flag::ack, 'A'}})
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
    return r;
  }
  std::uint32_t rcv() const { return irs + 1; }
  // SYN, SYN-ACK, ACK: established, with nothing recorded.
  void establish() {
    send(tcp::flag::syn, iss, 0);
    for (auto& f : t.wait(milliseconds(200))) {
      auto p = ip::parse(std::span(f).subspan(ethernet::header_size), true);
      if (!p || p->h.protocol != ip::proto::tcp)
        continue;
      auto s = tcp::parse(p->payload, p->h.source, p->h.destination, true);
      if (s && s->destination_port == sport && s->has(tcp::flag::syn)) {
        irs = s->sequence.v;
        have_irs = true;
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

// Runs `sc` against Linux and the native stack, each on a fresh connection; true if they
// answered alike. Both observations are printed when they differ.
bool same(const char* name, scenario sc) {
  const std::uint16_t port = next_port();
  std::string lin, nat;
  {
    linux_target t;
    session s{t, port};
    sc(s);
    lin = s.text;
  }
  {
    native_target t;
    session s{t, port};
    sc(s);
    nat = s.text;
  }
  if (lin != nat || std::getenv("SHOW"))
    std::fprintf(stderr, "  %s\n  linux:\n%s  native:\n%s", name, lin.c_str(), nat.c_str());
  return lin == nat;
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

TEST_CASE("tcp-diff: data with FIN is acknowledged with the FIN, then closed") {
  CHECK(same("data and FIN", [](session& s) {
    s.establish();
    s.send(FIN | ACK | PSH, s.snd, s.rcv(), 50);
    s.observe("50 bytes and FIN");
  }));
}
