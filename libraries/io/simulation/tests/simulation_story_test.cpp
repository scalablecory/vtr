// What the story of a run says of Ethernet frames, and that telling it changes nothing: the
// draws of each device are those that every seed in the tree relies on.
// Breaks rules on purpose, with any seeds, so `check.py done` gives it no new ones.
#include "fixed_traces.hpp"
#include "search_fixture.hpp"

#include <array>
#include <vtr/ethernet/ethernet.hpp>
#include <vtr/ip/echo.hpp>
#include <vtr/ip/packet.hpp>
#include <vtr/net/testing/sim_network.hpp>
#include <vtr/sim/devices.hpp>
#include <vtr/tcp/packet.hpp>
#include <vtr/udp/packet.hpp>

using namespace vtr;
using namespace vtr::sim::tests;
using time::milliseconds;
using time::seconds;

namespace {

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
    std::ranges::copy(packet, room.begin() + ethernet::header_size);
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
  CHECK(holds(text, back + "RST  arrives"));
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

TEST_CASE(
    "story: a connection that was there before the story is counted from what is first heard") {
  const auto text = told([](sim::test_bench&, wire& w) {
    const io::ipv4_endpoint a{four(1), 5000}, b{four(2), 80};
    using namespace tcp;
    const auto say = [&](std::uint32_t number, std::string_view data) {
      w.send(tcp::write_packet(room,
                               {.sequence = {number},
                                .acknowledgment = {77},
                                .flags = flag::ack,
                                .window = 500,
                                .payload = std::as_bytes(std::span(data))},
                               a, b));
    };
    say(3000000000u, "one");
    say(3000000003u, "two");
    say(3000000003u, "two");
    say(2999999997u, "old");
    w.send(tcp::write_packet(
        room, {.sequence = {77}, .acknowledgment = {3000000006u}, .flags = flag::ack, .window = 9},
        b, a));
    w.send(tcp::write_packet(room, {.sequence = {5}, .flags = flag::syn, .window = 100}, a, b));
  });
  const std::string there = "TCP 10.0.0.1:5000 -> 10.0.0.2:80  ";
  const std::string rest = "  has all before 1  window 500 or more  arrives";
  CHECK(holds(text, there + "bytes 1 to 3 \"one\"" + rest));
  CHECK(holds(text, there + "bytes 4 to 6 \"two\"" + rest));
  CHECK(holds(text, there + "bytes 4 to 6 \"two\" AGAIN" + rest));
  CHECK(holds(text, there + "bytes -2 to 0 \"old\" AGAIN" + rest));
  CHECK(holds(text, "80 -> 10.0.0.1:5000  has all before 7  window 9 or more  arrives"));
  CHECK(holds(text, there + "SYN  window 100  arrives")); // a new one, from its own start
}

TEST_CASE("story: a frame that does not set out, and one for an address that no card has") {
  const auto found = sim::search(1, [](sim::test_bench& bench) {
    wire w(bench);
    w.cable.config().tx_queue = 3;
    const io::ipv4_endpoint a{four(1), 5000}, b{four(2), 80};
    using namespace tcp;
    const auto say = [&](std::uint32_t number, std::uint8_t flags, std::string_view data) {
      w.send(tcp::write_packet(room,
                               {.sequence = {number},
                                .flags = flags,
                                .window = 500,
                                .payload = std::as_bytes(std::span(data))},
                               a, b));
    };
    const std::byte four_bytes[4]{};
    say(8, flag::syn, "");
    w.send(mac(9), 0x88cc, four_bytes);
    w.send(mac(1), 0x88cd, four_bytes); // the sender's own
    say(9, flag::ack, "hello");
    bench.run(nothing());
    say(9, flag::ack, "hello"); // the first that is sent
    bench.must(false, "the end");
  });
  const std::string& text = found.story;
  CHECK(holds(text, "4 bytes of type 88cc  no card has the address 02:00:00:00:00:09\n"));
  CHECK(holds(text, "4 bytes of type 88cd  no other card has the address "
                    "02:00:00:00:00:01\n"));
  const std::string hello = "bytes 1 to 5 \"hello\"  has all before 1  window 500 or more  ";
  CHECK(holds(text, hello + "NOT SENT: the queue of its card is full\n"));
  CHECK(lacks(text, "AGAIN"));
  CHECK(holds(text, hello + "would arrive at 0.002 s\n"));

  const auto good = sim::search(1, [](sim::test_bench& bench) {
    wire w(bench);
    w.cable.config().tx_queue = 1;
    w.send(mac(9), 0x88cc, {});
    w.send(mac(2), 0x88cc, {});
    bench.run(nothing());
  });
  CHECK_EQ(good.seen.messages, 2u);
  CHECK_EQ(good.seen.lost, 0u);
  CHECK_EQ(good.seen.dropped, 2u);
}

TEST_CASE("story: a frame that meets a full queue is told so, and those that found room not") {
  const auto found = sim::search(1, [](sim::test_bench& bench) {
    wire w(bench);
    w.cable.config().tx_queue = 1000;
    for (int i = 0; i < 520; ++i) // the queue of a card that nobody reads holds 512
      w.send(mac(2), 0x88cc, {});
    bench.run(nothing());
    bench.must(false, "it had {} too many", w.two.stats().rx_queue_drops);
  });
  CHECK_EQ(found.broken_rule, "it had 8 too many");
  CHECK_EQ(count(found.story, "arrives at 0.001 s, DROPPED: the queue there is full\n"), 8u);
  CHECK_EQ(count(found.story, "arrives at 0.001 s\n"), 12u);
}

TEST_CASE("story: a datagram for which nobody listens is told so, each copy by itself") {
  const auto found = sim::search(1, [](sim::test_bench& bench) {
    bench.network().config().latency = milliseconds(5);
    club c(bench);
    auto ear = std::make_optional(bench.socket("Eve"));
    const auto eve = ear->local_endpoint();
    bench.run_first([](club& in, io::ipv4_endpoint nobody) -> task<void> {
      (void)co_await in.sender.send_to(written(in.pool, "far"), nobody);
    }(c, {four(99), 1}));
    // The second copy finds the socket closed.
    bench.network().config() = {.latency = milliseconds(5), .jitter = seconds(1), .duplicate = 1};
    bench.when(
        [&] {
          return bench.world.now() > time::instant{} + milliseconds(5) &&
                 bench.world.pending_events() == 1;
        },
        "Eve is gone", [&] { ear.reset(); });
    bench.run([](club& in, io::ipv4_endpoint to) -> task<void> {
      (void)co_await in.sender.send_to(written(in.pool, "near"), to);
    }(c, eve));
    bench.must(false, "the end");
  });
  CHECK(holds(found.story, "Ann -> 10.0.0.99:1  \"far\"  arrives at 0.005 s, DROPPED: nobody "
                           "listens there\n"));
  CHECK(holds(found.story, "Ann -> Eve  \"near\"  arrives TWICE, at "));
  CHECK(holds(found.story, " s, DROPPED once: nobody listens there\n"));
  CHECK_EQ(found.seen.dropped, 0u); // of the good runs, and there was none
}

TEST_CASE("story: what is still on its way when the rule breaks has not arrived") {
  const auto found = sim::search(1, [](sim::test_bench& bench) {
    bench.network().config().latency = seconds(3);
    club c(bench);
    bench.run_first(c.send(2));
    bench.network().config().duplicate = 1;
    bench.run_first(c.send(1));
    bench.run_first(nap(bench.loop, milliseconds(2500)));
    bench.network().config().latency = seconds(1);
    bench.must(false, "the end");
  });
  CHECK(holds(found.story, "    0.000 s  Ann -> Bob  \"hello\"  arrives at 3.000 s\n"));
  CHECK(holds(found.story, "    1.000 s  Ann -> Bob  \"hello\"  would arrive at 4.000 s\n"));
  CHECK(holds(found.story, "  would arrive TWICE, at 4.000 s and 4.000 s\n"));
}

TEST_CASE("story: a message between the two copies of an earlier one does not overtake it") {
  const auto found = sim::search(1, [](sim::test_bench& bench) {
    club c(bench);
    // The copies of the first take 0 to 10 s, which this seed draws apart.
    bench.network().config() = {.jitter = seconds(10), .duplicate = 1};
    bench.run_first(c.send(1));
    bench.when([&] { return bench.world.pending_events() == 1; }, "the first copy is there",
               [&] {
                 bench.network().config() = {};
                 bench.start("between", c.send(1, "between"));
               });
    bench.run_first(nap(bench.loop, seconds(10)));
    bench.must(false, "the end");
  });
  CHECK(holds(found.story, "arrives TWICE, at "));
  CHECK(holds(found.story, "\"between\"  arrives at "));
  CHECK(lacks(found.story, "BEFORE"));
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
