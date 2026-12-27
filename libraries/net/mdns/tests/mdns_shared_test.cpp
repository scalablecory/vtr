// The responder on a computer whose other programs use port 5353 too: it knows its own
// messages, shares the computer's name with a program that says the same, and is the guest of
// one that does not (vtr/mdns/responder.hpp, no_observer). On virtual time (shared_cable.hpp).
#include <vtr/net/testing/sim_network.hpp>

#include "shared_cable.hpp"

#include <cstring>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vtr/mdns/own_messages.hpp>
#include <vtr/mdns/responder.hpp>
#include <vtr/mdns/testing/browse_messages.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
namespace browse_test = mdns::testing;
using namespace vtr::time;
using shared::cable;
using shared::computer;

namespace {

constexpr const char* host = "coffee.local";
constexpr const char* page = "Porch._http._tcp.local";
const io::ipv4_address own_four = io::ipv4_address::from_octets(10, 0, 0, 1);
const io::ipv4_address new_four = io::ipv4_address::from_octets(10, 0, 0, 9);
const io::ipv4_address far_four = io::ipv4_address::from_octets(10, 0, 0, 2);
const io::ipv6_address own_six = io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 1);
const io::ipv6_address far_six = io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 2);
const shared::endpoint group{io::ipv6_address::mapped(mdns::group), mdns::port};

// How often the names were renamed, for the responders of a program with two links.
struct alike {
  unsigned renames[2] = {};
  std::function<void()> wake_all;
};

// What a program on a system gives the responder: all its links share one list.
struct shares {
  mdns::own_messages* own;
  const computer* at;
  exec::executor* loop;
  unsigned link;
  int* probes_told;
  alike* names = nullptr;       // null: the program has one link
  const char* called = nullptr; // the computer's own name; null: not one that a program wants
  int* states_told = nullptr;
  void state_changed(mdns::state, const char*) noexcept {
    if (states_told != nullptr)
      ++*states_told;
  }
  bool is_computers(const char* name) noexcept {
    return called != nullptr && std::strcmp(called, name) == 0;
  }
  unsigned agree(std::size_t which, unsigned renames) noexcept {
    if (names == nullptr)
      return renames;
    // Links that rename each other for ever would send without end, and take all memory.
    VTR_ASSERT(renames < 10);
    if (renames > names->renames[which]) {
      names->renames[which] = renames;
      names->wake_all();
    }
    return names->renames[which];
  }
  void probe_sent(unsigned, unsigned, const char*) noexcept { ++*probes_told; }
  mdns::echo echo_of(std::span<const std::byte> message, const shared::endpoint& from) noexcept {
    return from.port() == mdns::port ? own->heard(message, link, loop->now()) : mdns::echo::no;
  }
  void sent(std::span<const std::byte> message) noexcept { own->sent(message, link, loop->now()); }
  bool is_own(const io::ipv6_address& a) noexcept { return at->has(a); }
};
using responder =
    mdns::responder<shared::port_socket, exec::executor, shares, alloc::default_pool, 1>;
static_assert(responder::shares_computer);
static_assert(!mdns::responder<shared::port_socket, exec::executor>::shares_computer);

io::ipv4_address four_of(void* at) noexcept { return static_cast<computer*>(at)->four; }
std::size_t six_of(void* at, std::span<io::ipv6_address> out) noexcept {
  const auto& all = static_cast<computer*>(at)->six;
  const std::size_t n = std::min(out.size(), all.size());
  std::copy_n(all.begin(), n, out.begin());
  return n;
}
task<void> run(responder& r, io::cancel_token stop) { co_await r.run(stop); }

// One program with a responder on one link.
struct program {
  program(net::testing::sim_network& net, computer& at, mdns::own_messages& own, unsigned link,
          std::uint64_t seed, bool with_page, duration poll = seconds(1), alike* names = nullptr,
          const char* called = nullptr)
      : socket(at),
        says(socket, net.ex, pool, &four_of, mdns::ipv6_options{.addresses = &six_of}, &at,
             {.seed = {seed, 7}, .hostname = "coffee", .address_poll = poll},
             shares{&own, &at, &net.ex, link, &probes_told, names, called, &states_told}) {
    if (with_page)
      REQUIRE(says.set_services(served));
    net.ex.spawn(run(says, stop.token()));
  }
  const mdns::service served[1] = {{.instance = "Porch", .type = "_http._tcp", .port = 80}};
  int probes_told = 0, states_told = 0;
  fixed_buffer_pool<2048, 8> pool;
  shared::port_socket socket;
  io::cancel_source stop;
  responder says;
};

struct house {
  net::testing::sim_network net;
  cable wire{net.ex};
  computer coffee{&wire, own_four, {own_six}};
  computer printer{&wire, far_four, {far_six}};
  mdns::own_messages own[2]{mdns::own_messages({1, 1}), mdns::own_messages({2, 2})};
  std::vector<std::unique_ptr<program>> programs;

  ~house() { end_all(); }
  void end_all() {
    for (auto& p : programs)
      p->stop.request_cancel();
    (void)net.run_until([&] { return net.ex.stats().live_tasks == 0; }, seconds(30));
    programs.clear();
  }
  // A program of its own on the computer "coffee"; at most two.
  program& start(bool with_page = false, duration poll = seconds(1)) {
    const std::size_t n = programs.size();
    REQUIRE(n < 2);
    programs.push_back(
        std::make_unique<program>(net, coffee, own[n], 0, n + 1, with_page, poll, nullptr, called));
    return *programs.back();
  }
  const char* called = nullptr; // the computer's own name, for the programs started from now on
  void advance(duration d) {
    const instant end = net.w.now() + d;
    net.w.at(end, [] {});
    (void)net.run_until([&] { return net.w.now() >= end; }, d + seconds(1));
  }
  void say(computer& from, browse_test::message m, const shared::endpoint& to = group) {
    from.on->send(from, to, m.bytes());
    advance(milliseconds(1));
  }
  // The messages from `from` on that `which` holds for.
  int count(std::size_t from, const std::function<bool(const shared::message&)>& which) const {
    return static_cast<int>(
        std::count_if(wire.log.begin() + static_cast<std::ptrdiff_t>(from), wire.log.end(), which));
  }
};

browse_test::message probe(const char* name = host) {
  return browse_test::message(0).question(browse_test::named(name), dns::type_any);
}
// What another responder of this computer says, that has the IPv4 address alone.
browse_test::message four_only(std::uint32_t ttl = 120) {
  return browse_test::message().a(host, own_four, ttl);
}
browse_test::message all_of_it(std::uint32_t ttl = 120) {
  return browse_test::message().a(host, own_four, ttl).aaaa(host, own_six, ttl);
}
bool says_host(const shared::message& m) { return m.names(host); }
bool asks_host(const shared::message& m) {
  return std::ranges::any_of(m.questions,
                             [](const auto& q) { return equal(q.qname, shared::named(host)); });
}
bool lasting_host(const shared::message& m) {
  return m.response && std::ranges::any_of(m.records, [](const shared::record& r) {
           return equal(r.name, shared::named(host)) && r.ttl == 120;
         });
}
bool asks_only_host(const shared::message& m) {
  return asks_host(m) && m.records.empty() && !m.response;
}

// The program is told of the other one while it probes, and is its guest.
program& start_as_guest(house& h, bool with_page, duration poll = seconds(1)) {
  program& p = h.start(with_page, poll);
  h.advance(milliseconds(300));
  REQUIRE(p.says.current() == mdns::state::probing);
  h.say(h.coffee, four_only());
  return p;
}

} // namespace

TEST_CASE("mdns-shared: a program that hears its own messages keeps its name") {
  house h;
  program& p = h.start(true);
  h.advance(seconds(5));
  CHECK_EQ(std::string(p.says.hostname()), "coffee");
  CHECK(p.says.current() == mdns::state::serving);
  CHECK(!p.says.guest());
  CHECK_EQ(p.says.stats().conflicts, 0u);
  CHECK_EQ(p.says.stats().tiebreaks_lost, 0u);
  CHECK_EQ(p.says.stats().probes, 3u);
  CHECK_EQ(p.probes_told, 3);
}

TEST_CASE("mdns-shared: two programs that say the same of one name both answer for it") {
  house h;
  program& a = h.start();
  program& b = h.start();
  h.advance(seconds(5));
  for (const program* p : {&a, &b}) {
    CHECK_EQ(std::string(p->says.hostname()), "coffee");
    CHECK(p->says.current() == mdns::state::serving);
    CHECK(!p->says.guest());
    CHECK_EQ(p->says.stats().conflicts, 0u);
  }
}

TEST_CASE("mdns-shared: when one of two programs ends, the other says their name again") {
  house h;
  program& a = h.start();
  h.start();
  h.advance(seconds(5));
  const std::size_t before = h.wire.log.size();
  a.stop.request_cancel();
  h.advance(seconds(3));
  // The goodbye, then the name again before a cache drops it, one second later (10.1).
  std::optional<instant> gone, back;
  for (std::size_t i = before; i < h.wire.log.size(); ++i) {
    const shared::message& m = h.wire.log[i];
    if (!m.names(host))
      continue;
    if (m.records.at(0).ttl == 0)
      gone = m.at;
    else if (gone && !back)
      back = m.at;
  }
  REQUIRE(gone.has_value());
  REQUIRE(back.has_value());
  CHECK(*back - *gone <= seconds(1));
}

TEST_CASE("mdns-shared: a name that another program of the computer defends with fewer "
          "addresses is left to it, and the services stay") {
  house h;
  program& p = h.start(true);
  h.advance(milliseconds(300));
  REQUIRE(p.says.current() == mdns::state::probing);
  const std::size_t before = h.wire.log.size();
  h.say(h.coffee, four_only());
  CHECK(p.says.guest());
  h.advance(seconds(5));
  CHECK_EQ(std::string(p.says.hostname()), "coffee");
  CHECK_EQ(p.says.stats().conflicts, 0u);
  CHECK(p.says.current() == mdns::state::serving);
  CHECK_EQ(h.count(before + 1, says_host), 0); // [before] is the other program's
  CHECK_EQ(h.count(before, [](const auto& m) { return asks_host(m) && m.questions.size() > 1; }),
           0);
  CHECK(h.count(before, [](const auto& m) { return m.response && m.names(page); }) >= 2);
  // The services point at the name, and are found.
  const std::size_t asked = h.wire.log.size();
  h.say(h.printer, browse_test::message(0).question(browse_test::named(page), dns::type_srv));
  h.advance(seconds(1));
  CHECK(h.count(asked, [](const auto& m) { return m.response && m.names(page, 1); }) >= 1);
  CHECK_EQ(h.count(asked, says_host), 0);
}

TEST_CASE("mdns-shared: a guest answers no question for the host, and tells no probe of it") {
  house h;
  program& p = start_as_guest(h, false);
  const int told = p.probes_told;
  h.advance(seconds(5));
  CHECK(p.says.current() == mdns::state::serving);
  CHECK_EQ(p.probes_told, told);
  const std::size_t before = h.wire.log.size();
  h.say(h.printer, probe());
  h.say(h.printer, browse_test::message(0).question(browse_test::named(host), dns::type_a));
  h.advance(seconds(2));
  CHECK_EQ(h.count(before, [](const auto& m) { return m.response; }), 0);
}

TEST_CASE("mdns-shared: a guest that ends takes back its services alone") {
  house h;
  program& p = start_as_guest(h, true);
  h.advance(seconds(5));
  const std::size_t before = h.wire.log.size();
  p.stop.request_cancel();
  h.advance(seconds(1));
  CHECK(h.count(before, [](const auto& m) { return m.names(page) && m.records[0].ttl == 0; }) >= 1);
  CHECK_EQ(h.count(before, says_host), 0);
}

TEST_CASE("mdns-shared: a program that serves the name leaves it to one of the computer that "
          "probes for it with fewer addresses, and defends its service") {
  house h;
  program& p = h.start(true);
  h.advance(seconds(5));
  REQUIRE(p.says.current() == mdns::state::serving);
  const std::size_t before = h.wire.log.size();
  h.say(h.coffee, probe()
                      .question(browse_test::named(page), dns::type_any)
                      .proposes()
                      .a(host, own_four, 120, browse_test::shared));
  h.advance(milliseconds(500));
  CHECK(p.says.guest());
  CHECK(p.says.current() == mdns::state::serving);
  CHECK(h.count(before, [](const auto& m) { return m.response && m.names(page); }) >= 1);
  CHECK_EQ(h.count(before + 1, says_host), 0);
}

TEST_CASE("mdns-shared: a partial answer of another program is no reason to give the name up") {
  house h;
  program& p = h.start();
  h.advance(seconds(5));
  h.say(h.coffee, four_only());
  CHECK(!p.says.guest());
  CHECK(p.says.current() == mdns::state::serving);
  CHECK_EQ(p.says.stats().conflicts, 0u);
}

TEST_CASE("mdns-shared: a name that another machine has is a conflict, also when a program of "
          "this computer says so") {
  for (const bool from_here : {false, true}) {
    house h;
    program& p = h.start();
    h.advance(milliseconds(300));
    h.say(from_here ? h.coffee : h.printer, browse_test::message().a(host, far_four));
    h.advance(seconds(5));
    CHECK_EQ(std::string(p.says.hostname()), "coffee-2");
    CHECK(!p.says.guest());
  }
}

TEST_CASE("mdns-shared: a guest takes the name a second after the other program's goodbye") {
  house h;
  program& p = start_as_guest(h, false);
  h.advance(seconds(5));
  REQUIRE(p.says.guest());
  h.say(h.coffee, four_only(0));
  h.advance(milliseconds(900));
  CHECK(p.says.guest());
  h.advance(milliseconds(200));
  CHECK(!p.says.guest());
  h.advance(seconds(4));
  CHECK_EQ(std::string(p.says.hostname()), "coffee");
  CHECK(p.says.current() == mdns::state::serving);
  CHECK(h.count(0, lasting_host) >= 3); // the other's one message, and two announcements
}

TEST_CASE("mdns-shared: a guest asks four times near the end of the other's records, and takes "
          "the name when nobody answers") {
  house h;
  const instant heard = h.net.w.now() + milliseconds(300);
  program& p = start_as_guest(h, false, duration::zero()); // nothing else wakes it
  const std::size_t before = h.wire.log.size();
  h.advance(seconds(119));
  std::vector<std::int64_t> asked; // when, in tenths of a percent of the records' 120 s
  for (std::size_t i = before; i < h.wire.log.size(); ++i)
    if (asks_only_host(h.wire.log[i]) && h.wire.log[i].to == group)
      asked.push_back((h.wire.log[i].at - heard).count_us() / 120'000);
  REQUIRE(asked.size() == 4);
  for (std::size_t i = 0; i < 4; ++i) {
    const std::int64_t due = 800 + 50 * static_cast<std::int64_t>(i);
    CHECK(asked[i] >= due);
    CHECK(asked[i] <= due + 21);
  }
  CHECK(p.says.guest());
  h.advance(seconds(6));
  CHECK(!p.says.guest());
  CHECK(p.says.current() == mdns::state::serving);
  CHECK_EQ(std::string(p.says.hostname()), "coffee");
}

TEST_CASE("mdns-shared: a guest whose question is answered stays one") {
  house h;
  program& p = start_as_guest(h, false);
  for (int round = 0; round < 4; ++round) {
    h.advance(seconds(100));
    CHECK(p.says.guest());
    h.say(h.coffee, four_only());
  }
  CHECK(p.says.guest());
}

TEST_CASE("mdns-shared: a program that probed and never announced loses the name after three "
          "questions") {
  house h;
  program& p = h.start();
  h.advance(seconds(5));
  const std::size_t before = h.wire.log.size();
  const instant yielded = h.net.w.now();
  h.say(h.coffee, probe().proposes().a(host, own_four, 120, browse_test::shared));
  REQUIRE(p.says.guest());
  h.advance(milliseconds(6900));
  std::vector<std::int64_t> asked;
  for (std::size_t i = before + 1; i < h.wire.log.size(); ++i)
    if (asks_only_host(h.wire.log[i]) && h.wire.log[i].to == group)
      asked.push_back((h.wire.log[i].at - yielded).count_us() / 1'000'000);
  CHECK(asked == (std::vector<std::int64_t>{1, 3}));
  CHECK(p.says.guest());
  h.advance(milliseconds(200));
  CHECK(!p.says.guest());
}

TEST_CASE("mdns-shared: a guest that hears the other say the same as it would answers too") {
  house h;
  program& p = start_as_guest(h, false);
  h.advance(seconds(5));
  h.say(h.coffee, all_of_it());
  h.advance(seconds(5));
  CHECK(!p.says.guest());
  CHECK(p.says.current() == mdns::state::serving);
  CHECK_EQ(std::string(p.says.hostname()), "coffee");
}

TEST_CASE("mdns-shared: no probe asks for a unicast answer, which may reach another program") {
  house h;
  h.start(true);
  h.advance(seconds(5));
  int questions = 0;
  for (const shared::message& m : h.wire.log)
    for (const auto& q : m.questions) {
      ++questions;
      CHECK_EQ(q.qclass & mdns::unicast_response, 0);
    }
  CHECK(questions >= 6);
}

TEST_CASE("mdns-shared: a program of this computer that asks for a unicast answer gets it by "
          "the group, a neighbor directly") {
  house h;
  h.start();
  h.advance(seconds(5));
  const auto ask = [&](computer& from) {
    const std::size_t before = h.wire.log.size();
    h.say(from, browse_test::message(0).question(browse_test::named(host), dns::type_a,
                                                 dns::class_in | mdns::unicast_response));
    h.advance(seconds(1));
    REQUIRE(h.wire.log.size() > before + 1);
    return h.wire.log[before + 1].to;
  };
  CHECK(ask(h.coffee) == group);
  CHECK(ask(h.printer) == (shared::endpoint{io::ipv6_address::mapped(far_four), mdns::port}));
}

TEST_CASE("mdns-shared: a new address that another program knows first is no conflict") {
  house h;
  program& p = h.start();
  h.advance(seconds(5));
  h.advance(milliseconds(100));
  h.coffee.four = new_four;
  h.say(h.coffee, browse_test::message().a(host, new_four).aaaa(host, own_six));
  h.advance(seconds(5));
  CHECK_EQ(p.says.stats().conflicts, 0u);
  CHECK_EQ(std::string(p.says.hostname()), "coffee");
  CHECK(p.says.current() == mdns::state::serving);
}

TEST_CASE("mdns-shared: a program on two links that are one cable says each link's addresses "
          "again, and then is quiet") {
  house h;
  cable wireless{h.net.ex};
  h.wire.bridged = &wireless;
  wireless.bridged = &h.wire;
  computer second{&wireless, new_four, {far_six}};
  mdns::own_messages& own = h.own[0];
  {
    program a(h.net, h.coffee, own, 0, 1, false);
    h.advance(seconds(5));
    REQUIRE(a.says.current() == mdns::state::serving);
    const std::uint64_t announced = a.says.stats().announcements;
    program b(h.net, second, own, 1, 2, false);
    h.advance(seconds(10));
    CHECK_EQ(std::string(a.says.hostname()), "coffee");
    CHECK_EQ(std::string(b.says.hostname()), "coffee");
    CHECK(a.says.stats().announcements > announced);
    const std::uint64_t after = a.says.stats().announcements + b.says.stats().announcements;
    CHECK(after <= 10);
    h.advance(seconds(60));
    CHECK_EQ(a.says.stats().announcements + b.says.stats().announcements, after);
    a.stop.request_cancel();
    b.stop.request_cancel();
    (void)h.net.run_until([&] { return h.net.ex.stats().live_tasks == 0; }, seconds(30));
  }
  h.wire.bridged = nullptr;
}

TEST_CASE("mdns-shared: a program that served the name before it became a guest says no goodbye "
          "for it") {
  house h;
  program& p = h.start(true);
  h.advance(seconds(5));
  h.say(h.coffee, probe().proposes().a(host, own_four, 120, browse_test::shared));
  REQUIRE(p.says.guest());
  h.advance(milliseconds(100));
  const std::size_t before = h.wire.log.size();
  p.stop.request_cancel();
  h.advance(seconds(1));
  CHECK(h.count(before, [](const auto& m) { return m.names(page) && m.records[0].ttl == 0; }) >= 1);
  CHECK_EQ(h.count(before, says_host), 0);
}

TEST_CASE("mdns-shared: a guest's program that runs again and ends at once says nothing") {
  house h;
  program& p = start_as_guest(h, true);
  h.advance(seconds(5));
  p.stop.request_cancel();
  h.advance(seconds(1));
  const std::size_t before = h.wire.log.size();
  io::cancel_source again;
  h.net.ex.spawn(run(p.says, again.token()));
  h.net.w.at(h.net.w.now() + microseconds(1), [] {});
  h.advance(microseconds(1));
  again.request_cancel();
  h.advance(seconds(1));
  CHECK_EQ(h.wire.log.size(), before);
}

TEST_CASE("mdns-shared: what an asker says it knows is no claim of its own") {
  house h;
  program& p = h.start();
  h.advance(seconds(5));
  // A question with a known answer, and a probe-like message of an unknown opcode.
  h.say(h.coffee, probe().a(host, own_four, 120, browse_test::shared));
  CHECK(!p.says.guest());
  h.say(h.coffee, browse_test::message(0x2800)
                      .question(browse_test::named(host), dns::type_any)
                      .proposes()
                      .a(host, own_four, 120, browse_test::shared));
  CHECK(!p.says.guest());
  h.say(h.coffee, probe().proposes().a(host, own_four, 120, browse_test::shared));
  CHECK(p.says.guest());
}

TEST_CASE("mdns-shared: another program's further address of this computer is no conflict") {
  house h;
  h.coffee.more = {io::ipv6_address::from_groups(0xfd00, 0, 0, 0, 0, 0, 0, 7)};
  program& p = h.start();
  h.advance(milliseconds(300));
  h.say(h.coffee, all_of_it().aaaa(host, h.coffee.more[0]));
  CHECK(p.says.guest());
  h.advance(seconds(5));
  CHECK(p.says.guest());
  CHECK_EQ(p.says.stats().conflicts, 0u);
  // The other one serves, and its messages hold more than we would say.
  h.say(h.coffee, all_of_it().aaaa(host, h.coffee.more[0]));
  CHECK(p.says.guest());
  CHECK_EQ(p.says.stats().conflicts, 0u);
}

TEST_CASE("mdns-shared: a guest leaves the name's conflicts to the program that answers for it") {
  house h;
  program& p = start_as_guest(h, true);
  // The far machine's probe wins against ours (8.2), and its response is a conflict (9).
  h.say(h.printer, probe()
                       .question(browse_test::named(page), dns::type_any)
                       .proposes()
                       .a(host, far_four, 120, browse_test::shared));
  h.say(h.printer, browse_test::message().a(host, far_four));
  h.advance(seconds(5));
  h.say(h.printer, browse_test::message().a(host, far_four));
  h.advance(seconds(5));
  CHECK_EQ(p.says.stats().tiebreaks_lost, 0u);
  CHECK_EQ(p.says.stats().conflicts, 0u);
  CHECK_EQ(std::string(p.says.hostname()), "coffee");
  CHECK(p.says.guest());
}

TEST_CASE("mdns-shared: an answer that was planned does not deny the other program's addresses") {
  house h;
  h.coffee.six = {};
  h.coffee.more = {own_six};
  program& p = h.start();
  h.advance(seconds(5));
  // Truncated: the answer, that there is no IPv6 address, waits for the rest (7.2).
  h.say(h.printer, browse_test::message(0x0200).question(browse_test::named(host), dns::type_aaaa));
  const std::size_t before = h.wire.log.size();
  h.say(h.coffee, probe()
                      .proposes()
                      .a(host, own_four, 120, browse_test::shared)
                      .aaaa(host, own_six, 120, browse_test::shared));
  CHECK(p.says.guest());
  h.advance(milliseconds(800));
  CHECK_EQ(h.count(before + 1, says_host), 0);
}

TEST_CASE("mdns-shared: a guest that has another address, or a cable again, asks for the name "
          "anew") {
  for (const bool cable_again : {false, true}) {
    house h;
    program& p = start_as_guest(h, false);
    h.advance(seconds(5));
    REQUIRE(p.says.guest());
    if (cable_again)
      p.says.link_changed(true);
    else
      h.coffee.four = new_four;
    h.advance(seconds(5));
    CHECK(!p.says.guest());
    CHECK(p.says.current() == mdns::state::serving);
  }
}

TEST_CASE("mdns-shared: an address that goes is taken back, though another program knew it "
          "first") {
  house h;
  program& p = h.start();
  h.advance(seconds(5));
  h.advance(milliseconds(100));
  const std::size_t before = h.wire.log.size();
  h.coffee.four = {};
  h.wire.send(h.coffee, {mdns::group6, mdns::port},
              probe().proposes().aaaa(host, own_six, 120, browse_test::shared).bytes());
  h.advance(seconds(5));
  CHECK(h.count(before, [](const shared::message& m) {
    return m.response && std::ranges::any_of(m.records, [](const shared::record& r) {
             return r.type == dns::type_a && r.ttl == 0;
           });
  }) >= 1);
  CHECK(!p.says.guest());
}

TEST_CASE("mdns-shared: a guest asks at a bounded pace, however short or long the other's "
          "records live") {
  const auto asked = [](std::uint32_t ttl, duration wait) {
    house h;
    h.start();
    h.advance(milliseconds(300));
    h.say(h.coffee, four_only(ttl));
    const std::size_t before = h.wire.log.size();
    h.advance(wait);
    return h.count(before, asks_only_host);
  };
  CHECK_EQ(asked(1, milliseconds(7900)), 0); // as for ten seconds
  CHECK(asked(1, milliseconds(9900)) > 0);
  CHECK_EQ(asked(4'000'000, seconds(2800)), 0); // as for an hour
  CHECK(asked(4'000'000, seconds(3000)) > 0);
}

namespace {
// Whether a message gives the host an address, in a probe too; not whether it asks for it.
bool gives_address(const shared::message& m) {
  return std::ranges::any_of(m.records, [](const shared::record& r) {
    return equal(r.name, shared::named(host)) &&
           (r.type == dns::type_a || r.type == dns::type_aaaa);
  });
}
// When the host was asked for without a claim, in tenths of a second from `from`.
std::vector<std::int64_t> questions(const house& h, std::size_t before, instant from) {
  std::vector<std::int64_t> all;
  for (std::size_t i = before; i < h.wire.log.size(); ++i)
    if (asks_only_host(h.wire.log[i]) && h.wire.log[i].to == group)
      all.push_back((h.wire.log[i].at - from).count_us() / 100'000);
  return all;
}
browse_test::message proposal(bool all_addresses) {
  auto m = probe().proposes().a(host, own_four, 120, browse_test::shared);
  return all_addresses ? m.aaaa(host, own_six, 120, browse_test::shared) : m;
}
// A program that has the computer's own name, since no other one answered for it.
program& start_and_take(house& h) {
  h.called = "coffee";
  program& p = h.start();
  h.advance(seconds(10));
  REQUIRE(!p.says.guest());
  REQUIRE(p.says.current() == mdns::state::serving);
  return p;
}
} // namespace

TEST_CASE("mdns-shared: the computer's own name is asked for three times, and taken when nobody "
          "has answered after seven seconds") {
  house h;
  h.called = "coffee";
  const instant began = h.net.w.now();
  program& p = h.start(true);
  h.advance(milliseconds(6900));
  CHECK(p.says.guest());
  CHECK(p.says.awaits_holder());
  CHECK_EQ(h.count(0, gives_address), 0); // neither proposed nor announced
  CHECK(h.count(0, [](const auto& m) { return m.response && m.names(page); }) > 0);
  const std::vector<std::int64_t> asked = questions(h, 0, began);
  REQUIRE(asked.size() == 3);
  CHECK(asked[0] <= 1);
  CHECK(asked[1] >= 10 && asked[1] <= 11);
  CHECK(asked[2] >= 30 && asked[2] <= 31);
  h.advance(milliseconds(300));
  CHECK(!p.says.guest());
  CHECK(!p.says.awaits_holder());
  CHECK(h.count(0, gives_address) > 0); // its probe
  CHECK_EQ(h.count(0, lasting_host), 0);
  h.advance(milliseconds(800));
  CHECK(h.count(0, lasting_host) > 0);
  CHECK_EQ(std::string(p.says.hostname()), "coffee");
}

TEST_CASE("mdns-shared: a computer that answers for its own name keeps it, whatever it says of it "
          "and whatever happens") {
  for (const bool all_addresses : {false, true}) {
    house h;
    h.called = "coffee";
    program& p = h.start();
    h.advance(milliseconds(200));
    REQUIRE(p.says.awaits_holder());
    h.say(h.coffee, proposal(all_addresses));
    CHECK(p.says.awaits_holder()); // It wants the name, and does not have it yet.
    const int told = p.states_told;
    const auto answer = [&] { h.say(h.coffee, all_addresses ? all_of_it() : four_only()); };
    answer();
    CHECK(!p.says.awaits_holder());
    CHECK_EQ(p.states_told, told + 1);
    CHECK(p.says.guest());
    for (int i = 0; i < 3; ++i) {
      h.advance(seconds(100));
      answer();
    }
    h.coffee.four = new_four;
    h.advance(milliseconds(1100));
    CHECK(p.says.awaits_holder());
    h.say(h.coffee, browse_test::message().a(host, new_four));
    CHECK(!p.says.awaits_holder());
    p.says.link_changed(true);
    h.advance(milliseconds(200));
    CHECK(p.says.awaits_holder());
    h.say(h.coffee, browse_test::message().a(host, new_four));
    h.advance(seconds(20));
    CHECK(p.says.guest());
    // What it said itself is all that was said.
    CHECK_EQ(h.count(0, gives_address), 7);
    CHECK_EQ(p.says.stats().conflicts, 0u);
  }
}

TEST_CASE("mdns-shared: who has taken the computer's own name gives it back to a responder that "
          "comes later, without a word") {
  for (const bool all_addresses : {false, true}) {
    house h;
    program& p = start_and_take(h);
    const std::size_t before = h.wire.log.size();
    for (int i = 0; i < 3; ++i) {
      h.say(h.coffee, proposal(all_addresses));
      CHECK(p.says.guest());
      h.advance(milliseconds(249));
    }
    h.say(h.coffee, all_addresses ? all_of_it() : four_only());
    h.advance(seconds(20));
    CHECK(p.says.guest());
    CHECK_EQ(h.count(before, gives_address), 4); // the other's
    CHECK_EQ(p.says.stats().conflicts, 0u);
  }
}

TEST_CASE("mdns-shared: a responder that begins while the computer's own name is being taken gets "
          "it") {
  house h;
  h.called = "coffee";
  program& p = h.start();
  h.advance(milliseconds(7300));
  REQUIRE(!p.says.guest());
  REQUIRE(p.says.current() == mdns::state::probing);
  const std::size_t before = h.wire.log.size();
  h.say(h.coffee, proposal(false));
  CHECK(p.says.guest());
  h.advance(milliseconds(900));
  h.say(h.coffee, four_only());
  h.advance(seconds(20));
  CHECK_EQ(h.count(before, gives_address), 2);
  CHECK_EQ(p.says.stats().conflicts, 0u);
}

TEST_CASE(
    "mdns-shared: of two programs that want the computer's own name one has it, and the other "
    "after it") {
  house h;
  program& first = start_and_take(h);
  program& second = h.start();
  h.advance(seconds(10));
  CHECK(second.says.guest());
  CHECK(!second.says.awaits_holder());
  first.stop.request_cancel();
  h.advance(seconds(1));
  CHECK(second.says.awaits_holder());
  h.advance(seconds(8));
  CHECK(!second.says.guest());
  CHECK(second.says.current() != mdns::state::probing);
}

TEST_CASE("mdns-shared: two programs that begin at once take the computer's own name both") {
  house h;
  h.called = "coffee";
  program& first = h.start();
  program& second = h.start();
  h.advance(seconds(20));
  // Which of them, or both, is their timing's: not nobody.
  CHECK(!first.says.guest() || !second.says.guest());
  CHECK(!first.says.awaits_holder());
  CHECK(!second.says.awaits_holder());
  CHECK_EQ(first.says.stats().conflicts + second.says.stats().conflicts, 0u);

  // The probe of another one that crosses ours: if both stepped back, both would try again
  // seven seconds later, and cross again.
  house crossing;
  crossing.called = "coffee";
  program& p = crossing.start();
  crossing.advance(milliseconds(7300));
  REQUIRE(p.says.current() == mdns::state::probing);
  crossing.say(crossing.coffee, proposal(true));
  CHECK(!p.says.guest());
}

TEST_CASE("mdns-shared: a responder that says goodbye may be starting anew, and has seven seconds "
          "for it") {
  house h;
  h.called = "coffee";
  program& p = h.start();
  h.advance(milliseconds(200));
  h.say(h.coffee, four_only());
  h.advance(seconds(5));
  const int told = p.states_told;
  h.say(h.coffee, four_only(0));
  CHECK(p.says.awaits_holder());
  CHECK_EQ(p.states_told, told + 1);
  h.advance(milliseconds(6900));
  CHECK(p.says.guest());
  CHECK_EQ(h.count(0, gives_address), 2); // the other's two
  h.advance(seconds(2));
  CHECK(!p.says.guest());
}

TEST_CASE("mdns-shared: who has the computer's own name and gets another address says it at once") {
  house h;
  program& p = start_and_take(h);
  h.coffee.four = new_four;
  h.advance(seconds(3));
  CHECK(!p.says.guest());
  CHECK(p.says.current() != mdns::state::probing);
  // But where the cable was away the system's responder may begin again too.
  p.says.link_changed(true);
  h.advance(milliseconds(200));
  CHECK(p.says.awaits_holder());
}

TEST_CASE("mdns-shared: a name that another machine has leads to the computer's own, which the "
          "computer answers for") {
  house h;
  h.called = "coffee-2";
  program& p = h.start();
  h.advance(milliseconds(300));
  h.say(h.printer, browse_test::message().a(host, far_four));
  CHECK_EQ(std::string(p.says.hostname()), "coffee-2");
  CHECK(p.says.awaits_holder());
}

namespace {
// The computer has a second cable, and one program is on both.
struct two_cables : house {
  cable air{net.ex};
  computer by_air{&air, new_four, {io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 9)}};
  computer phone{&air, far_four, {far_six}};
  alike names;

  two_cables() {
    programs.push_back(
        std::make_unique<program>(net, coffee, own[0], 0, 1, true, duration::zero(), &names));
    programs.push_back(
        std::make_unique<program>(net, by_air, own[0], 1, 2, true, duration::zero(), &names));
    names.wake_all = [this] {
      for (auto& p : programs)
        p->says.address_changed();
    };
    advance(seconds(5));
  }
  ~two_cables() { end_all(); }
};
} // namespace

TEST_CASE("mdns-shared: a name that is taken on one link is given up on the others too") {
  two_cables h;
  const std::size_t before = h.wire.log.size();
  for (int i = 0; i < 2; ++i) { // the first is answered by asking again (9), the second takes it
    h.say(h.phone, browse_test::message().a(host, far_four));
    h.advance(milliseconds(100));
  }
  h.advance(seconds(5));
  for (const auto& p : h.programs) {
    CHECK_EQ(std::string(p->says.hostname()), "coffee-2");
    CHECK_EQ(std::string(p->says.instance_name(0)), "Porch");
    CHECK(p->says.current() == mdns::state::serving);
  }
  CHECK_EQ(h.programs[0]->says.stats().conflicts, 0u); // the wire heard of none
  // There: a goodbye for the old name and what pointed at it, and three probes for the new, each
  // to the groups of both families.
  CHECK_EQ(h.count(before,
                   [](const auto& m) {
                     return m.response && m.names(host) && m.names(page) && m.records[0].ttl == 0;
                   }),
           2);
  CHECK_EQ(h.count(before,
                   [](const auto& m) {
                     return !m.response && m.names("coffee-2.local") && !m.questions.empty();
                   }),
           6);
}

TEST_CASE("mdns-shared: a service that is taken on one link is renamed on all, and the host's "
          "name stays") {
  two_cables h;
  const std::size_t before = h.wire.log.size();
  for (int i = 0; i < 2; ++i) {
    h.say(h.phone, browse_test::message().srv(browse_test::named(page), "phone.local", 81));
    h.advance(milliseconds(100));
  }
  h.advance(seconds(5));
  for (const auto& p : h.programs) {
    CHECK_EQ(std::string(p->says.hostname()), "coffee");
    CHECK_EQ(std::string(p->says.instance_name(0)), "Porch (2)");
    CHECK(p->says.current() == mdns::state::serving);
  }
  CHECK_EQ(h.count(before, [](const auto& m) { return m.names(page) && m.records[0].ttl == 0; }),
           2); // to the groups of both families
  CHECK_EQ(h.count(before, [](const auto& m) { return m.names(host) && m.records[0].ttl == 0; }),
           0);
}

TEST_CASE("mdns-shared: own messages are known for two seconds, once on each link") {
  mdns::own_messages own({3, 4});
  const std::byte one[3] = {std::byte{1}, std::byte{2}, std::byte{3}};
  const std::byte other[3] = {std::byte{1}, std::byte{2}, std::byte{4}};
  const instant t = instant{} + seconds(10);
  CHECK(own.heard(one, 0, instant{}) == mdns::echo::no);
  own.sent(one, 5, t);
  CHECK(own.heard(other, 5, t) == mdns::echo::no);
  CHECK(own.heard(one, 5, t) == mdns::echo::here);
  CHECK(own.heard(one, 5, t) == mdns::echo::no); // another program's, the same to the byte
  CHECK(own.heard(one, 31, t) == mdns::echo::other_link);
  CHECK(own.heard(one, 31, t) == mdns::echo::no);
  own.sent(one, 5, t);
  own.sent(one, 5, t);
  CHECK(own.heard(one, 5, t) == mdns::echo::here);
  CHECK(own.heard(one, 5, t + milliseconds(1999)) == mdns::echo::here);
  own.sent(one, 5, t);
  CHECK(own.heard(one, 5, t + seconds(2)) == mdns::echo::no);
}

TEST_CASE("mdns-shared: a full list of own messages forgets the oldest") {
  mdns::own_messages own({3, 4});
  const instant t = instant{} + seconds(10);
  const auto number = [](std::size_t i) { return std::array{static_cast<std::byte>(i)}; };
  for (std::size_t i = 0; i <= mdns::own_messages::capacity; ++i)
    own.sent(number(i), 0, t);
  CHECK(own.heard(number(0), 0, t) == mdns::echo::no);
  for (std::size_t i = 1; i <= mdns::own_messages::capacity; ++i)
    CHECK(own.heard(number(i), 0, t) == mdns::echo::here);
}
