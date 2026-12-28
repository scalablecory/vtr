// What the story of a run says of Ethernet frames, and that telling it changes nothing: the
// draws of each device are those that every seed in the tree relies on.
#include "fixed_traces.hpp"

#include <array>
#include <cstring>
#include <string>
#include <vtr/ethernet/ethernet.hpp>
#include <vtr/ip/echo.hpp>
#include <vtr/ip/packet.hpp>
#include <vtr/net/testing/sim_network.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/sim/devices.hpp>
#include <vtr/sim/search.hpp>
#include <vtr/tcp/packet.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/udp/packet.hpp>

using namespace vtr;
using time::milliseconds;
using time::seconds;

namespace {

bool holds(const std::string& text, const std::string& part) {
  if (text.find(part) != std::string::npos)
    return true;
  std::fprintf(stderr, "no \"%s\" in:\n%s\n", part.c_str(), text.c_str());
  return false;
}
bool lacks(const std::string& text, const std::string& part) {
  if (text.find(part) == std::string::npos)
    return true;
  std::fprintf(stderr, "\"%s\" in:\n%s\n", part.c_str(), text.c_str());
  return false;
}

constexpr io::mac_address mac(std::uint8_t last) { return {{2, 0, 0, 0, 0, last}}; }
constexpr io::ipv4_address four(std::uint8_t last) {
  return io::ipv4_address::from_octets(10, 0, 0, last);
}
constexpr io::ipv6_address six(std::uint8_t last) {
  io::ipv6_address a{};
  a.bytes[0] = 0xfe;
  a.bytes[1] = 0x80;
  a.bytes[15] = last;
  return a;
}

// Three cards on one cable, and frames written by hand.
struct wire {
  explicit wire(sim::test_bench& bench) : cable(bench.devices, {.latency = milliseconds(1)}) {}
  sim::ethernet_segment cable;
  sim::packet_port one{cable, mac(1)}, two{cable, mac(2)}, three{cable, mac(3)};
  paged_buffer_pool<> pool{1600};

  // From the first card.
  void send(io::mac_address to, std::uint16_t type, std::span<const std::byte> packet) {
    lease frame = pool.try_acquire();
    const auto room =
        frame.append(static_cast<std::uint32_t>(ethernet::header_size + packet.size()));
    ethernet::write(room, {to, mac(1), type});
    std::memcpy(room.data() + ethernet::header_size, packet.data(), packet.size());
    (void)one.try_transmit(std::move(frame));
  }
  void send(ip::written packet, std::uint16_t type = ethernet::type_ipv4) {
    send(mac(2), type, *packet);
  }
};
using sends = void (*)(sim::test_bench&, wire&);

// The story of what `send` sends.
std::string told(sends send) {
  return sim::search(1,
                     [send](sim::test_bench& bench) {
                       wire w(bench);
                       send(bench, w);
                       bench.run([]() -> task<void> { co_return; }());
                       bench.must(false, "the end");
                     })
      .story;
}
std::array<std::byte, 1500> room;

} // namespace

TEST_CASE("story: a TCP connection is told with numbers from its start, and what goes again") {
  const auto text = told([](sim::test_bench&, wire& w) {
    const io::ipv4_endpoint a{four(1), 5000}, b{four(2), 80};
    const auto say = [&](tcp::segment s, bool back = false) {
      w.send(back ? tcp::write_packet(room, s, b, a) : tcp::write_packet(room, s, a, b));
    };
    const std::string_view page = "GET / HTTP/1.1\r\nHost: a\r\n\r\n"; // 27 bytes
    const auto data = std::as_bytes(std::span(page));
    using namespace tcp;
    // Its numbers pass zero on the way.
    say({.sequence = {0xffffffff}, .flags = flag::syn, .window = 1000, .wscale = 2});
    say({.sequence = {7000},
         .acknowledgment = {0},
         .flags = flag::syn | flag::ack,
         .window = 2000,
         .wscale = 3},
        true);
    say({.sequence = {0},
         .acknowledgment = {7001},
         .flags = flag::ack,
         .window = 500,
         .payload = data});
    say({.sequence = {0},
         .acknowledgment = {7001},
         .flags = flag::ack,
         .window = 500,
         .payload = data});
    segment sacks{.sequence = {7001}, .acknowledgment = {27}, .flags = flag::ack, .window = 0};
    sacks.sack_count = 1;
    sacks.sack[0] = {{40}, {50}};
    say(sacks, true);
    say({.sequence = {27},
         .acknowledgment = {7001},
         .flags = flag::ack | flag::fin,
         .window = 500});
    say({.sequence = {7001}, .flags = flag::rst, .window = 0}, true);
  });
  const std::string there = "    0.000 s  TCP 10.0.0.1:5000 -> 10.0.0.2:80  ",
                    back = "    0.000 s  TCP 10.0.0.2:80 -> 10.0.0.1:5000  ";
  CHECK(holds(text, there + "SYN  window 1000  arrives at 0.001 s\n"));
  CHECK(holds(text, back + "SYN  has all before 1  window 2000  arrives"));
  const std::string page = "bytes 1 to 27 \"GET / HTTP/1.1...\"";
  CHECK(holds(text, there + page + "  has all before 1  window 2000  arrives"));
  CHECK(holds(text, there + page + " AGAIN  has all before 1  window 2000  arrives"));
  CHECK(holds(text, back + "has all before 28 and 41 to 50  window 0  arrives"));
  CHECK(holds(text, there + "FIN  has all before 1  window 2000  arrives"));
  CHECK(holds(text, back + "RST  window 0  arrives"));
}

TEST_CASE("story: over IPv6 too, and a window is scaled only when both sides offered it") {
  const auto text = told([](sim::test_bench&, wire& w) {
    const io::ipv6_endpoint a{six(1), 5000}, b{six(2), 80};
    using namespace tcp;
    w.send(tcp::write_packet(
               room, {.sequence = {9}, .flags = flag::syn, .window = 100, .wscale = 2}, a, b),
           ethernet::type_ipv6);
    w.send(tcp::write_packet(room,
                             {.sequence = {5},
                              .acknowledgment = {10},
                              .flags = flag::syn | flag::ack,
                              .window = 200},
                             b, a),
           ethernet::type_ipv6);
    w.send(tcp::write_packet(
               room, {.sequence = {10}, .acknowledgment = {6}, .flags = flag::ack, .window = 100},
               a, b),
           ethernet::type_ipv6);
  });
  CHECK(holds(text, "TCP [fe80::1]:5000 -> [fe80::2]:80  has all before 1  window 100  arrives"));
}

TEST_CASE("story: UDP, ICMP, ARP and what is none of them are told in words") {
  const auto text = told([](sim::test_bench&, wire& w) {
    w.send(udp::write_packet(room, io::ipv4_endpoint{four(1), 68}, io::ipv4_endpoint{four(2), 67},
                             std::string_view("hello")));
    w.send(udp::write_packet(room, io::ipv6_endpoint{six(1), 1}, io::ipv6_endpoint{six(2), 53},
                             std::string_view("\1\2")),
           ethernet::type_ipv6);
    const std::byte echo[8]{std::byte{8}}, solicitation[8]{std::byte{135}}, odd[8]{std::byte{77}};
    w.send(ip::write_packet(room, ip::proto::icmp, echo, four(1), four(2)));
    w.send(ip::write_packet(room, ip::proto::icmp, odd, four(1), four(2)));
    w.send(ip::write_packet(room, ip::v6::next::icmp6, solicitation, six(1), six(2)),
           ethernet::type_ipv6);
    w.send(ip::write_packet(room, 200, odd, four(1), four(2)));
    std::byte arp[ethernet::arp_size];
    const auto say_arp = [&](ethernet::arp_op op, io::ipv4_address from, io::ipv4_address to) {
      ethernet::write_arp(arp, {op, mac(1), from, mac(2), to});
      w.send(mac(2), ethernet::type_arp, arp);
    };
    say_arp(ethernet::arp_op::request, four(1), four(2));
    say_arp(ethernet::arp_op::request, four(1), four(1));
    say_arp(ethernet::arp_op::reply, four(1), four(2));
    w.send(mac(2), 0x88cc, odd);
    // The first part of a longer packet.
    auto part = ip::write_packet(room, ip::proto::udp, echo, four(1), four(2));
    (*part)[6] = std::byte{0x20};
    w.send(part);
  });
  CHECK(holds(text, "UDP 10.0.0.1:68 -> 10.0.0.2:67  \"hello\"  arrives"));
  CHECK(holds(text, "UDP [fe80::1]:1 -> [fe80::2]:53  2 bytes: 01 02  arrives"));
  CHECK(holds(text, "ICMP 10.0.0.1 -> 10.0.0.2  echo request  arrives"));
  CHECK(holds(text, "ICMP 10.0.0.1 -> 10.0.0.2  type 77  arrives"));
  CHECK(holds(text, "ICMPv6 fe80::1 -> fe80::2  neighbor solicitation  arrives"));
  CHECK(holds(text, "IP 10.0.0.1 -> 10.0.0.2  protocol 200, 8 bytes  arrives"));
  CHECK(holds(text, "ARP 10.0.0.1 asks who has 10.0.0.2  arrives"));
  CHECK(holds(text, "ARP announces 10.0.0.1  arrives"));
  CHECK(holds(text, "ARP 10.0.0.1 is at 02:00:00:00:00:01  arrives"));
  CHECK(holds(text, "8 bytes of type 88cc  arrives"));
  CHECK(holds(text, "IP 10.0.0.1 -> 10.0.0.2  a fragment of 8 bytes  arrives"));
}

TEST_CASE("story: a frame for one card is one message, and one for all is one to each") {
  const auto text = told([](sim::test_bench& bench, wire& w) {
    bench.name(mac(1), "lamp");
    bench.name(mac(2), "switch");
    bench.name(mac(3), "phone");
    const std::byte nothing[4]{};
    w.send(mac(2), 0x88cc, nothing);
    w.cable.config().corrupt = 1;
    w.send(io::mac_address{{255, 255, 255, 255, 255, 255}}, 0x88cd, nothing);
    w.cable.config().loss = 1;
    w.send(mac(3), 0x88ce, nothing);
  });
  CHECK(holds(text,
              "\"the end\"\n    0.000 s  lamp -> switch  4 bytes of type 88cc  arrives at "
              "0.001 s\n    0.000 s  lamp -> switch  4 bytes of type 88cd  arrives at 0.001 "
              "s, DAMAGED\n    0.000 s  lamp -> phone  4 bytes of type 88cd  arrives at 0.001 "
              "s, DAMAGED\n    0.000 s  lamp -> phone  4 bytes of type 88ce  LOST\n"));
  CHECK(lacks(text, "phone  4 bytes of type 88cc"));
}

TEST_CASE("story: a trial tells of a world that the test brought, until that one ends") {
  const auto found = sim::search(1, [](sim::trial& trial) {
    {
      net::testing::sim_network n(trial.seed());
      trial.watch(n.w);
      auto& one = n.add_host(1);
      n.add_host(2);
      auto listener = n.hosts[1]->net.tcp_listen(80);
      trial.must(n.run([](net::stack& net) -> task<void> {
        (void)co_await net.tcp_connect({net::testing::addr(2), 80});
      }(one.net)),
                 "it connects");
    }
    trial.note("over");
    trial.must(false, "the end");
  });
  CHECK(holds(found.story, "asks who has "));
  CHECK(holds(found.story, ":80  SYN  "));
  CHECK(holds(found.story, "  over\n"));
  CHECK(holds(found.story, "\"the end\""));
}

TEST_CASE("story: the draws of each device stay as they are, watched or not") {
  // Changed on purpose, a draw changes the run of every seed in the tree: then each test that
  // names one looks at another run, and may no longer reach what it was written for.
  constexpr std::uint64_t kept[] = {
      0x2796b28b1a57fadd, 0x6a7a2c9f571cb391, 0x8e4c74ebbd383a4f, 0x5f6b6267231179b5, // datagrams
      0xa3f2c149b679b0b6, 0xfdea40ee75f8535d, 0x0a28072911167024, 0xe4ba5d49bc27e81e, // frames
      0x594c7e1c0d04fe7d, 0x88b199ad464df888, 0xf096b87caa6b3eef, 0xc6be9b3cc5763ec0, // bytes
  };
  std::size_t at = 0;
  for (const auto& [name, run] : fixed_traces::runs)
    for (const std::uint64_t seed : {1, 2})
      for (const bool foul : {false, true}) {
        sim::world alone(seed);
        const std::uint64_t hash = run(alone, foul);
        if (hash != kept[at])
          std::fprintf(stderr, "  %s, seed %d, %s: 0x%llx\n", name, static_cast<int>(seed),
                       foul ? "foul" : "calm", static_cast<unsigned long long>(hash));
        CHECK(hash == kept[at]);
        sim::trial trial(seed);
        sim::world watched(seed);
        trial.watch(watched);
        CHECK(run(watched, foul) == kept[at]);
        ++at;
      }
  CHECK_EQ(at, std::size(kept));
}
