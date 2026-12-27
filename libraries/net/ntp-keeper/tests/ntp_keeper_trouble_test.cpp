// ntp::ask on a machine that has trouble itself: sockets that fail every time, no random numbers,
// no memory for a lookup, no cable.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vector>
#include <vtr/io/testing/failing.hpp>
#include <vtr/net/connect.hpp>
#include <vtr/net/testing/made_up_network.hpp>
#include <vtr/ntp/ask.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::literals;
using net::testing::expect_failure;
using ntp::ask_error;

namespace {

// What the machine of a test does wrong, and what was asked of it.
constexpr io::ipv6_address v4(std::uint8_t a, std::uint8_t b, std::uint8_t c, std::uint8_t d) {
  return io::ipv6_address::mapped(io::ipv4_address::from_octets(a, b, c, d));
}
struct machine {
  std::vector<io::ipv6_address> bound{};
  unsigned sends = 0;
  unsigned receives = 0;
  bool no_bind = false;
  bool random = true;
  dns::status lookups = dns::status::ok; // how both end
  io::ipv6_address server = v4(192, 0, 2, 1);
  std::optional<net::connect_error> trouble{};
  std::optional<io::ipv6_address> also{};  // a second address of the name
  void (*throws)() = nullptr;              // what a call about `server` ends with
  bool binding = false, receiving = false; // that call is bind or a receive, not a send
  std::vector<io::ipv6_address> asked{};
  io::error fails = io::error::network_unreachable; // each send that does not throw
};

struct failing_socket {
  using endpoint_type = io::ipv6_endpoint;
  io::testing::ready_raising<io::completion<io::datagram_info<endpoint_type>>,
                             io::is_datagram_outcome>
  receive_from(vtr::lease buffer, io::cancel_token = {}) {
    ++of->receives;
    if (of->throws && of->receiving)
      of->throws();
    return {{std::unexpected(io::error::connection_refused), std::move(buffer)}};
  }
  io::testing::ready_raising<io::completion<std::size_t>, io::is_datagram_outcome>
  send_to(vtr::lease buffer, endpoint_type to, io::cancel_token = {}) {
    ++of->sends;
    of->asked.push_back(to.address());
    if (of->throws && !of->binding && !of->receiving && to.address() == of->server)
      of->throws();
    return {{std::unexpected(of->fails), std::move(buffer)}};
  }
  [[nodiscard]] endpoint_type local_endpoint() const noexcept { return {}; }
  machine* of = nullptr;
};
struct its_names {
  task<dns::result> resolve(const char*, std::uint16_t type, io::cancel_token) {
    dns::result got;
    got.type = type;
    const bool second = of->also && of->also->is_v4_mapped() == (type == dns::type_a);
    const io::ipv6_address& at = second ? *of->also : of->server;
    const bool four = at.is_v4_mapped();
    got.code = of->lookups;
    if (got.code == dns::status::ok && four == (type == dns::type_a)) {
      got.count = 1;
      const std::span bytes = std::as_bytes(std::span(at.bytes));
      std::ranges::copy(four ? bytes.last(4) : bytes, got.addresses[0].begin());
    }
    co_return got;
  }
  machine* of;
};
struct its_chance {
  bool fill(std::span<std::byte> out) noexcept {
    for (std::byte& each : out)
      each = std::byte{7};
    return of->random;
  }
  machine* of;
};

// A made-up network's time, with this machine on it.
struct bad_network : net::testing::made_up_network {
  using socket_type = failing_socket;
  using resolver_type = its_names;
  explicit bad_network(machine& at) : of(&at), chance{&at} {}
  socket_type bind(io::ipv6_endpoint at) {
    if (of->no_bind)
      raise<out_of_space>(errc::no_space);
    if (of->throws && of->binding && at.address() == of->server)
      of->throws();
    of->bound.push_back(at.address());
    return {of};
  }
  resolver_type resolver() { return {of}; }
  its_chance& entropy() noexcept { return chance; }
  [[nodiscard]] std::optional<net::connect_error> trouble() const noexcept { return of->trouble; }
  machine* of;
  its_chance chance;
};

// Why asking `server` on this machine fails, and how long that took.
std::pair<ask_error, time::duration> why(machine& at, const char* server) {
  bad_network net(at);
  const time::instant begin = net.loop().now();
  try {
    net::run(net, [&](auto& on) { return ntp::ask(on, server); });
  } catch (const failure& e) {
    for (const auto& each : ntp::errors_of(ask_error{}).entries)
      if (e.is(each.code))
        return {each.code, net.loop().now() - begin};
    throw;
  }
  CHECK(false);
  return {ask_error::bad_options, {}};
}

} // namespace

TEST_CASE(
    "ntp-keeper trouble: sockets that fail every time are tried now and then, not without end") {
  machine at;
  const auto [code, took] = why(at, "lab.example");
  CHECK(code == ask_error::no_way);
  CHECK_EQ(took.ns, (10_s).ns);
  CHECK_EQ(at.sends, 10u);                                 // each second
  CHECK(at.receives > 900 && at.receives < 1002);          // each hundredth of one
  CHECK(at.bound == std::vector{io::ipv6_address::any()}); // one socket for all of it
}

TEST_CASE("ntp-keeper trouble: a server on this computer is asked from the loopback address") {
  // A socket on 127.0.0.1 reaches all of 127.0.0.0/8, one on 127.0.0.53 is that machine's alone.
  const std::pair<io::ipv6_address, io::ipv6_address> table[] = {
      {v4(127, 0, 0, 1), v4(127, 0, 0, 1)},
      {v4(127, 0, 0, 53), v4(127, 0, 0, 1)},
      {io::ipv6_address::loopback(), io::ipv6_address::loopback()}};
  for (const auto& [server, own] : table) {
    machine at{.server = server};
    (void)why(at, "here.example");
    CHECK(at.bound == std::vector{own});
  }
}

TEST_CASE("ntp-keeper trouble: an address that the system throws for does not end the call") {
  // What is thrown, what the caller is told of an address alone, and how often that is asked.
  constexpr struct {
    void (*throws)();
    ask_error told;
    unsigned sends;
  } kinds[] = {
      {[] { raise<connection_failure>(errc::host_unreachable); }, ask_error::no_way, 10},
      {[] { raise<invalid_argument>(errc::invalid_argument); }, ask_error::no_way, 2},
      {[] { raise<io_failure>(errc::io_failure); }, ask_error::held_back, 2}}; // as a firewall
  const io::ipv6_address other = v4(192, 0, 2, 7);
  for (const auto& [throws, told, sends] : kinds) {
    for (const bool binding : {false, true}) {
      machine at{.server = io::ipv6_address::loopback(), // has a socket of its own
                 .also = other,
                 .throws = throws,
                 .binding = binding};
      const auto [code, took] = why(at, "lab.example");
      CHECK(code == told);
      CHECK_EQ(took.ns, (10_s).ns);
      CHECK_EQ(std::ranges::count(at.asked, other), 10); // each second, as if it were alone
    }
    machine mute{.throws = throws};
    const auto [code, took] = why(mute, "lab.example");
    CHECK(code == told);
    CHECK_EQ(took.ns, sends == 2 ? (1_s).ns : (10_s).ns);
    CHECK_EQ(mute.sends, sends);
    machine deaf{.throws = throws, .receiving = true};
    CHECK(why(deaf, "lab.example").first == ask_error::no_way);
    CHECK(deaf.receives > 900 && deaf.receives < 1002);
  }
}

TEST_CASE("ntp-keeper trouble: a machine without IPv6 says so at once, or asks over IPv4") {
  constexpr void (*kinds[])() = {[] { raise<connection_failure>(errc::network_unreachable); },
                                 [] { raise<invalid_argument>(errc::network_unreachable); }};
  const io::ipv6_address other = v4(192, 0, 2, 7);
  for (void (*const throws)() : kinds) {
    for (const bool binding : {false, true}) {
      machine at{.server = io::ipv6_address::loopback(), .throws = throws, .binding = binding};
      const auto [code, took] = why(at, "lab.example");
      CHECK(code == ask_error::only_ipv6);
      CHECK_EQ(took.ns, 0);
      CHECK_EQ(at.sends, binding ? 0u : 1u);

      machine both{.server = io::ipv6_address::loopback(),
                   .also = other,
                   .throws = throws,
                   .binding = binding};
      CHECK(why(both, "lab.example").first == ask_error::no_way);
      CHECK_EQ(std::ranges::count(both.asked, other), 10);
      CHECK_EQ(both.sends, binding ? 10u : 11u);
    }
  }
}

TEST_CASE("ntp-keeper trouble: a machine out of memory says so, whatever the address") {
  for (const bool receiving : {false, true}) {
    machine at{.also = io::ipv6_address::loopback(),
               .throws = [] { raise<out_of_space>(errc::no_buffer_space); },
               .receiving = receiving};
    bad_network net(at);
    bool thrown = false;
    try {
      net::run(net, [](auto& on) { return ntp::ask(on, "lab.example"); });
    } catch (const out_of_space& e) {
      thrown = e.is(errc::no_buffer_space);
    }
    CHECK(thrown);
  }
  machine full{.fails = io::error::no_buffer_space}; // which may pass, so it is tried on
  const auto [code, took] = why(full, "lab.example");
  CHECK(code == ask_error::no_memory);
  CHECK_EQ(took.ns, (10_s).ns);
}

TEST_CASE("ntp-keeper trouble: a lookup that fails says why") {
  const std::pair<dns::status, ask_error> table[] = {
      {dns::status::no_such_name, ask_error::no_such_name},
      {dns::status::no_data, ask_error::no_such_name},
      {dns::status::local_name, ask_error::local_name},
      {dns::status::timed_out, ask_error::names_silent},
      {dns::status::server_failure, ask_error::names_failed},
      {dns::status::no_servers, ask_error::names_failed},
      {dns::status::no_resources, ask_error::no_memory}};
  for (const auto& [ended, code] : table) {
    machine at{.lookups = ended};
    const auto [found, took] = why(at, "lab.example");
    CHECK(found == code);
    CHECK_EQ(took.ns, 0);
    CHECK(at.bound.empty());
  }
}

TEST_CASE("ntp-keeper trouble: the machine's own trouble is told where it explains the silence") {
  const std::pair<net::connect_error, ask_error> table[] = {
      {net::connect_error::no_cable, ask_error::no_cable},
      {net::connect_error::no_address, ask_error::no_address},
      {net::connect_error::not_running, ask_error::not_running}};
  for (const auto& [trouble, code] : table) {
    machine silent{.trouble = trouble};
    CHECK(why(silent, "lab.example").first == code);
    machine nameless{.lookups = dns::status::no_servers, .trouble = trouble};
    CHECK(why(nameless, "lab.example").first == code);
    // A name server that says that there is no such name was reached.
    machine wrong_name{.lookups = dns::status::no_such_name, .trouble = trouble};
    CHECK(why(wrong_name, "lab.example").first == ask_error::no_such_name);
  }
  // That there is no name server explains why a name is not found, and nothing else.
  machine nameless{.lookups = dns::status::no_servers,
                   .trouble = net::connect_error::no_name_server};
  CHECK(why(nameless, "lab.example").first == ask_error::no_name_server);
  machine silent{.trouble = net::connect_error::no_name_server};
  CHECK(why(silent, "lab.example").first == ask_error::no_way);
}

TEST_CASE("ntp-keeper trouble: without random numbers nothing is sent") {
  machine at{.random = false};
  CHECK(why(at, "lab.example").first == ask_error::no_random_numbers);
  CHECK(at.bound.empty());
}

TEST_CASE("ntp-keeper trouble: what bind throws is what the caller gets") {
  machine at{.no_bind = true};
  bad_network net(at);
  bool thrown = false;
  try {
    net::run(net, [](auto& on) { return ntp::ask(on, "lab.example"); });
  } catch (const out_of_space&) {
    thrown = true;
  }
  CHECK(thrown);
}

TEST_CASE("ntp-keeper trouble: this computer's clock is as sure as its steps and the look at it") {
  ntp::answer told{};
  told.error = 1_ms;
  told.when = time::instant{} + 5_s;
  constexpr std::int64_t july = timebase::days_from_civil(2026, 7, 1) * 86400;
  told.told = *timebase::leap_table::builtin().to_tai({july, 0, false});
  // A second later the clock says 250 ms after what is right.
  ntp::detail::clock_reading seen{.unix_ns = static_cast<std::uint64_t>(july) * 1'000'000'000 +
                                             1'250'000'000,
                                  .step = 1_ms,
                                  .before = told.when + 1_s,
                                  .after = told.when + 1_s};
  const auto off = [&] { return ntp::detail::compare(told, seen).offset.ahead().ms(); };
  const auto error = [&] { return ntp::detail::compare(told, seen).error; };
  CHECK(off() > 250.4999 && off() < 250.5001);     // the middle of the millisecond that it says
  CHECK(error() >= 1515_us && error() <= 1516_us); // half of one, and 15 us of drift
  seen.step = 100_ns;
  CHECK(off() > 250.00004 && off() < 250.00006);
  CHECK(error() >= 1015_us && error() <= 1016_us);
  // The program was held up for 20 ms, before it read the clock or behind that.
  seen.after = seen.before + 20_ms;
  CHECK(off() > 240 && off() < 240.0001);
  CHECK(error() >= 11'015_us && error() <= 11'017_us);
}

namespace {
// As much of a network as a look at its clock needs. The look takes 3 ms.
struct slow_clock {
  time::instant loop_time{};
  [[nodiscard]] std::uint64_t unix_ms() {
    loop_time += 3_ms;
    return 1'782'907'200'123;
  }
};
struct slow_fine_clock : slow_clock {
  [[nodiscard]] std::uint64_t unix_ns() { return unix_ms() * 1'000'000 + 456; }
};
template <class Clock>
struct computer {
  struct its_loop {
    Clock* clock;
    [[nodiscard]] time::instant now() const { return clock->loop_time; }
  };
  Clock& wall_clock() { return clock; }
  its_loop loop() { return {&clock}; }
  Clock clock{};
};
} // namespace

TEST_CASE("ntp-keeper trouble: a clock is read as fine as it is, and the look at it is timed") {
  computer<slow_clock> coarse;
  const auto ms = ntp::detail::read_clock(coarse);
  CHECK_EQ(ms.unix_ns, 1'782'907'200'123'000'000u);
  CHECK_EQ(ms.step.ns, (1_ms).ns);
  CHECK_EQ((ms.after - ms.before).ns, (3_ms).ns);
  computer<slow_fine_clock> fine;
  const auto ns = ntp::detail::read_clock(fine);
  CHECK_EQ(ns.unix_ns, 1'782'907'200'123'000'456u);
  CHECK_EQ(ns.step.ns, 100);
  CHECK_EQ((ns.after - ns.before).ns, (3_ms).ns);
}
