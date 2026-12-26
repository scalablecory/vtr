// net::machine whose cable is out for a moment, once or often: its IPv6 addresses' checks, the
// routers that it asks and those that answer; and the tasks that it leaves behind.
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/core/endian.hpp>
#include <vtr/coro/detached.hpp>
#include <vtr/ethernet/ethernet.hpp>
#include <vtr/ip/icmp6.hpp>
#include <vtr/ip/ipv6.hpp>

#include "machine_lab.hpp"

namespace {
namespace icmp6 = ip::icmp6;
namespace v6 = ip::v6;

task<void> pause(machine_type& net, time::duration span) {
  (void)co_await net.loop().sleep_for(span);
}
task<void> pull(machine_type& net, time::duration out) {
  net.card().unplug();
  co_await pause(net, out);
  net.card().plug_in();
}

// One on the office's cable that hears the ICMPv6 messages of the machine under test, and may
// answer them.
class neighbor {
public:
  neighbor(office_with_lab& in, std::uint8_t number)
      : in_(in), number_(number),
        port_(in.office.network.seg, io::mac_address{{0x02, 0, 0, 0, 1, number}}) {}
  neighbor(const neighbor&) = delete;
  neighbor& operator=(const neighbor&) = delete;

protected:
  ~neighbor() = default;
  using message = std::span<const std::byte>;
  [[nodiscard]] exec::executor& loop() const { return in_.office.loop; }
  [[nodiscard]] io::cancel_token closing() const { return in_.close.token(); }
  // Calls `hear(is_unspecified_source, message)` for each, until the office closes.
  template <class Hear>
  task<void> listen(Hear hear) {
    while (true) {
      auto got = co_await port_.receive(buffers_.try_acquire(), closing());
      if (!got.status)
        co_return;
      const auto frame = got.buffer.bytes();
      constexpr std::size_t head = ethernet::header_size + v6::header_size;
      if (frame.size() >= head + 8 && frame[11] == std::byte{200} && // office_board's number
          load_be16(&frame[12]) == ethernet::type_ipv6 && frame[20] == std::byte{v6::next::icmp6})
        hear(frame[22] == std::byte{0}, frame.subspan(head));
    }
  }
  void say(const io::ipv6_address& from, std::span<std::byte> text) {
    const auto to = io::ipv6_address::all_nodes();
    icmp6::seal(from, to, text);
    lease packet = buffers_.try_acquire();
    const auto frame = packet.append(
        static_cast<std::uint32_t>(ethernet::header_size + v6::header_size + text.size()));
    ethernet::write(frame,
                    {io::mac_address::for_ipv6_multicast(to), port_.mac(), ethernet::type_ipv6});
    v6::header header;
    header.payload_length = static_cast<std::uint16_t>(text.size());
    header.next_header = v6::next::icmp6;
    header.hop_limit = 255;
    header.source = from;
    header.destination = to;
    v6::write(frame.subspan(ethernet::header_size), header);
    std::ranges::copy(text, frame.subspan(ethernet::header_size + v6::header_size).begin());
    (void)port_.try_transmit(std::move(packet));
  }
  office_with_lab& in_;
  std::uint8_t number_;
  sim::packet_port port_;
  paged_buffer_pool<> buffers_{2048};
};

// A router that answers each question after `late`. It tells of 2001:db8:0:<number>::/64, or with
// `bare` of no prefix.
struct asked_router : neighbor {
  time::duration late = 300_ms;
  bool bare = false, silent = false;
  std::vector<time::instant> asked;

  asked_router(office_with_lab& in, std::uint8_t number) : neighbor(in, number) {
    loop().spawn(serve());
  }
  [[nodiscard]] double least_apart() const {
    double least = 1000;
    for (std::size_t i = 1; i < asked.size(); ++i)
      least = std::min(least, seconds_of(asked[i] - asked[i - 1]));
    return least;
  }

private:
  task<void> serve() {
    co_await listen([this](bool, message text) {
      if (text[0] != std::byte{icmp6::type::router_solicitation})
        return;
      asked.push_back(loop().now());
      if (!silent)
        loop().spawn(answer());
    });
  }
  task<void> answer() {
    const auto slept = co_await loop().sleep_for(late, closing());
    if (!slept)
      co_return;
    std::array<std::byte, 48> text{};
    text[0] = std::byte{icmp6::type::router_advertisement};
    store_be16(&text[6], 1800); // a default router, for so many seconds
    std::byte* const option = &text[16];
    option[0] = std::byte{icmp6::nd::option::prefix_information};
    option[1] = std::byte{4};
    option[2] = std::byte{64};
    option[3] = std::byte{0xc0};
    store_be32(option + 4, 86'400);
    store_be32(option + 8, 86'400);
    v6::write_address(option + 16,
                      io::ipv6_address::from_groups(0x2001, 0xdb8, 0, number_, 0, 0, 0, 0));
    say(io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 1, number_),
        std::span(text).first(bare ? 16 : 48));
  }
};

// Somebody who has each IPv6 address that the machine is about to take, and says so.
struct squatter : neighbor {
  int said = 0;
  explicit squatter(office_with_lab& in) : neighbor(in, 0x55) { loop().spawn(serve()); }

private:
  task<void> serve() {
    co_await listen([this](bool nobody, message heard) {
      if (heard[0] != std::byte{icmp6::type::neighbor_solicitation} || !nobody)
        return;
      ++said;
      const io::ipv6_address mine = v6::read_address(&heard[8]);
      std::array<std::byte, 32> text{};
      const std::size_t size = icmp6::nd::write_na(text, mine, false, true, port_.mac());
      say(mine, std::span(text).first(size));
    });
  }
};

// The lab is reached over IPv6, and without `four` nothing else is.
void lab_on_six(office_with_lab& in, bool four) {
  (void)in.lab_machine->add_ipv6_address(lab6_address);
  if (!four)
    in.office.dhcp.now = manner::silent;
}

// Whether a connection over IPv6 answers right after the cable has come and gone `times` times,
// and 20 s later.
struct pulls {
  time::duration out;
  int times = 1;
  time::duration in{};
};
task<bool> survives(machine_type& net, bool four, pulls plan) {
  while (net.ipv6().now().address.is_any() || (four && net.ipv4().now().address.is_any()))
    co_await pause(net, 100_ms);
  co_await pause(net, 5_s);
  auto open = co_await net.connect({lab6_address, lab_port});
  const bool before = co_await asks(*open, 'a');
  CHECK(before);
  for (int time = 0; time < plan.times; ++time) {
    co_await pull(net, plan.out);
    co_await pause(net, plan.in);
  }
  try {
    const bool now = co_await asks(*open, 'b');
    co_await pause(net, 20_s);
    const bool later = co_await asks(*open, 'c');
    co_return now&& later;
  } catch (const failure&) {
    co_return false;
  }
}
} // namespace

TEST_CASE("machine: a router that tells of no prefix does not speak for the one that does") {
  for (const bool four : {true, false})
    for (const auto late : {500_ms, 1500_ms, 3500_ms})
      for (std::uint64_t seed = 1; seed <= 3; ++seed) {
        office_with_lab in({}, seed);
        lab_on_six(in, four);
        asked_router ours(in, 1), other(in, 2);
        ours.late = late;
        other.late = 100_ms;
        other.bare = true;
        CHECK(net::run(in.net, [&](auto& on) { return survives(on, four, {.out = 2_s}); }));
        in.office.finish(in.close); // before the routers go
      }
}

TEST_CASE("machine: a cable that comes and goes ends no IPv6 connection while it is the same "
          "network") {
  for (const bool four : {true, false})
    for (const auto plugged : {300_ms, 1200_ms, 3000_ms})
      for (const auto out : {600_ms, 3000_ms, 9000_ms})
        for (std::uint64_t seed = 1; seed <= 3; ++seed) {
          office_with_lab in({}, seed);
          lab_on_six(in, four);
          asked_router ours(in, 1);
          const pulls plan{.out = out, .times = 4, .in = plugged};
          const bool kept = net::run(in.net, [&](auto& on) { return survives(on, four, plan); });
          CHECK(kept);
          if (!kept)
            std::printf("four %d, out %.1f s, in %.1f s, seed %d\n", four, seconds_of(out),
                        seconds_of(plugged), static_cast<int>(seed));
          in.office.finish(in.close);
        }
}

namespace {
task<void> pulled_after(office_with_lab& in, asked_router& from, manner dhcp, pulls plan) {
  co_await pause(in.net, 30_s);
  from.silent = true;
  from.asked.clear();
  in.office.dhcp.now = dhcp;
  for (int time = 0; time < plan.times; ++time) {
    co_await pull(in.net, plan.out);
    co_await pause(in.net, plan.in);
  }
  co_await pause(in.net, 60_s);
}
} // namespace

TEST_CASE("machine: a router that is silent is asked three times for one return of the cable, and "
          "never twice within 4 s") {
  struct world {
    bool four;
    manner then; // the DHCP server, after the pull
  };
  for (const world& each : {world{false, manner::silent}, world{true, manner::silent},
                            world{true, manner::refuses}, world{true, manner::honest}})
    for (const pulls& plan :
         {pulls{.out = 2_s}, pulls{.out = 15_s}, pulls{.out = 600_ms, .times = 10, .in = 1300_ms}})
      for (std::uint64_t seed = 1; seed <= 5; ++seed) {
        office_with_lab in({}, seed);
        lab_on_six(in, each.four);
        asked_router ours(in, 1);
        net::run(in.net, [&](auto&) { return pulled_after(in, ours, each.then, plan); });
        CHECK(!ours.asked.empty());
        if (plan.times == 1)
          CHECK_EQ(ours.asked.size(), 3u);
        CHECK(ours.least_apart() >= 4);
        in.office.finish(in.close);
      }
}

TEST_CASE("machine: a second run asks the routers as the first did") {
  office_with_lab in;
  lab_on_six(in, false);
  asked_router ours(in, 1);
  ours.silent = true;
  net::run(in.net, [](auto& on) { return pause(on, 40_s); });
  CHECK_EQ(ours.asked.size(), 3u);
  net::run(in.net, [](auto& on) { return pause(on, 40_s); });
  CHECK_EQ(ours.asked.size(), 6u);
  in.office.finish(in.close);
}

namespace {
struct taken {
  bool link_local = false, address = false;
};
// With `first` the cable is put in only after that time. It is in for `in_for` then, and out.
task<taken> out_during_the_check(machine_type& net, std::optional<time::duration> first,
                                 time::duration in_for, time::duration out) {
  if (first) {
    co_await pause(net, *first);
    net.card().plug_in();
  }
  co_await pause(net, in_for);
  co_await pull(net, out);
  co_await pause(net, 40_s);
  co_return taken{.link_local = !net.tcp_ip().ipv6_link_local().is_any(),
                  .address = !net.ipv6().now().address.is_any()};
}
} // namespace

TEST_CASE("machine: no address is used whose check the cable interrupted (RFC 4862 5.4)") {
  for (const bool somebody_has_them : {true, false})
    for (const std::optional<time::duration> first : {std::optional(3000_ms), {}})
      for (const auto in_for : {100_ms, 300_ms, 600_ms, 1000_ms, 1500_ms, 2500_ms, 3000_ms})
        for (const auto out : {600_ms, 2000_ms, 5000_ms, 12000_ms})
          for (std::uint64_t seed = 1; seed <= 3; ++seed) {
            office_with_lab in({}, seed);
            lab_on_six(in, false);
            asked_router ours(in, 1);
            std::optional<squatter> bad;
            if (somebody_has_them)
              bad.emplace(in);
            if (first)
              in.net.card().unplug();
            const taken told = net::run(
                in.net, [&](auto& on) { return out_during_the_check(on, first, in_for, out); });
            CHECK_EQ(told.link_local, !somebody_has_them);
            CHECK_EQ(told.address, !somebody_has_them);
            CHECK(!bad || bad->said != 0);
            in.office.finish(in.close);
          }
}

namespace {
// Tries again at once, whenever a connect fails.
task<void> stubborn(machine_type& net, int& tries, const bool& enough) {
  while (!enough && tries < 10'000) { // so that the test ends
    ++tries;
    try {
      auto open = co_await net.connect(lab);
      std::array<std::byte, 1> room;
      (void)co_await open->read(lease::borrow(room));
    } catch (const failure&) {
    }
  }
}
task<void> leaves_stubborn(machine_type& net, int& tries, const bool& enough) {
  start_detached(stubborn(net, tries, enough));
  co_await pause(net, 15_s);
}
// How many connects fail in ten seconds, by address or by name.
task<int> fails_often(machine_type& net, bool by_name) {
  net.card().unplug();
  co_await pause(net, 15_s);
  auto names = net.resolver();
  const time::instant until = net.loop().now() + 10_s;
  int tries = 0;
  for (; net.loop().now() < until && tries < 10'000; ++tries)
    try {
      if (by_name)
        (void)co_await net::connect(net, names, "lab.example", lab_port);
      else
        (void)co_await net.connect(lab);
    } catch (const failure&) {
    }
  co_return tries;
}
} // namespace

TEST_CASE("machine: a task that tries again as soon as it fails stops nobody") {
  {
    office_with_lab in;
    int tries = 0;
    bool enough = false;
    net::run(in.net, [&](auto& on) { return leaves_stubborn(on, tries, enough); });
    CHECK(tries < 1000);
    enough = true;
    net::run(in.net, [](auto& on) { return pause(on, 1_s); });
  }
  for (const bool by_name : {false, true}) {
    office_with_lab in;
    const int tries = net::run(in.net, [&](auto& on) { return fails_often(on, by_name); });
    CHECK(tries > 100);
    CHECK(tries <= 500);
  }
}

namespace {
task<void> blinks(exec::executor& loop, time::duration span, bool& over) {
  (void)co_await loop.sleep_for(span);
  over = true;
}
task<void> leaves_lamp(machine_type& net, time::duration span, bool throws, bool& over) {
  start_detached(blinks(net.loop(), span, over));
  auto names = net.resolver();
  auto open = co_await net::connect(net, names, "lab.example", lab_port);
  const bool answered = co_await asks(open, 'a');
  CHECK(answered);
  if (throws)
    raise<state_conflict>(errc::closed);
}
} // namespace

TEST_CASE("machine: at its end it says that a task which nobody waits for still sleeps") {
  for (const auto span : {1_s, 3600_s})
    for (const bool throws : {false, true}) {
      office_with_lab in;
      bool over = false;
      try {
        net::run(in.net, [&](auto& on) { return leaves_lamp(on, span, throws, over); });
        CHECK(!throws);
      } catch (const state_conflict&) {
        CHECK(throws);
      }
      CHECK_EQ(over, span == 1_s);
      CHECK_EQ(in.board.told().size(), over ? 0u : 1u);
      if (!over)
        CHECK(std::string_view(in.board.told().front()).contains("nobody waits for"));
      net::run(in.net, [&](auto& on) { return pause(on, 3600_s); });
      CHECK(over);
      CHECK_EQ(in.net.loop().armed_timers(), 0u); // the machine has none of its own
    }
}
