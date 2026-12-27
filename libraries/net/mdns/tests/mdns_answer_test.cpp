// mdns_browse_test: the answer to one question (answer.hpp), and what a browse_table tells a
// driver whose program takes its news in its own time.
#include <cstring>
#include <memory>
#include <optional>
#include <vtr/mdns/answer.hpp>
#include <vtr/mdns/browse.hpp>
#include <vtr/mdns/testing/browse_messages.hpp>
#include <vtr/mdns/trouble.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace mdns::testing;
using time::instant;
using time::milliseconds;
using time::seconds;

namespace {
const auto grinder = io::ipv4_address::from_octets(10, 0, 0, 10);
const auto other = io::ipv4_address::from_octets(10, 0, 0, 11);

// Through a copy of exactly the message's size, so that a read past its end is seen.
std::optional<io::ipv4_address> asked_in(std::span<const std::byte> bytes,
                                         const char* host = "grinder.local") {
  const auto copy = std::make_unique<std::byte[]>(bytes.size());
  if (!bytes.empty())
    std::memcpy(copy.get(), bytes.data(), bytes.size());
  return mdns::address_in({copy.get(), bytes.size()}, named(host));
}
std::optional<io::ipv4_address> asked_in(message& m) { return asked_in(m.bytes()); }
} // namespace

TEST_CASE("mdns-answer: the address of the host that was asked for, wherever it stands") {
  CHECK(asked_in(message().a("grinder.local", grinder)) == grinder);
  CHECK(asked_in(message().a("GRINDER.local", grinder, 120, shared)) == grinder);
  message both;
  CHECK(asked_in(both.question(named("grinder.local"), dns::type_a)
                     .a("kettle.local", other)
                     .a("grinder.local", grinder)) == grinder);
  for (const std::size_t section : {8u, 10u}) { // the counts of authority and additional records
    const auto whole = both.bytes();
    std::vector<std::byte> moved(whole.begin(), whole.end());
    store_be16(moved.data() + 6, 1);
    store_be16(moved.data() + section, 1);
    CHECK(asked_in(moved) == grinder);
  }
}

TEST_CASE("mdns-answer: a host's addresses, the first of each kind") {
  constexpr auto wide = io::ipv6_address::from_groups(0x2001, 0xdb8, 0, 0, 0, 0, 0, 0x11);
  constexpr auto near_by = io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 0x11);
  message m;
  m.aaaa("grinder.local", near_by)
      .aaaa("grinder.local", io::ipv6_address::loopback())
      .aaaa("grinder.local", wide)
      .aaaa("grinder.local", io::ipv6_address::from_groups(0x2001, 0xdb8, 0, 0, 0, 0, 0, 0x12))
      .a("grinder.local", grinder)
      .a("grinder.local", other);
  const auto all = mdns::addresses_in(m.bytes(), named("grinder.local"));
  CHECK(all.four == grinder);
  CHECK(all.six == wide);
  CHECK(all.link_local == near_by);
  const auto none = mdns::addresses_in(m.bytes(), named("kettle.local"));
  CHECK(!none.four && !none.six && !none.link_local);
}

TEST_CASE("mdns-answer: what is no answer gives none") {
  CHECK(!asked_in(message().a("kettle.local", other)));
  CHECK(!asked_in(message(0).a("grinder.local", grinder)));        // a question, with known answers
  CHECK(!asked_in(message().a("grinder.local", grinder, 0)));      // it takes it back
  CHECK(!asked_in(message().a("grinder.local", grinder, 120, 3))); // another class
  std::byte six[6]{};
  store_be32(six, grinder.value);
  CHECK(!asked_in(message().record(named("grinder.local"), dns::type_a, unique, 120, six)));
  CHECK(!asked_in(
      message().record(named("grinder.local"), dns::type_aaaa, unique, 120, std::span(six, 4))));
}

TEST_CASE("mdns-answer: an address that no host can have is passed over for the next") {
  for (const auto& address :
       {io::ipv4_address{}, io::ipv4_address{0xffffffffu}, io::ipv4_address{0x7f000001u},
        io::ipv4_address::from_octets(224, 0, 0, 251)})
    CHECK(asked_in(message().a("grinder.local", address).a("grinder.local", grinder)) == grinder);
}

TEST_CASE("mdns-answer: a message cut anywhere is read as far as it goes") {
  message m;
  m.question(named("grinder.local"), dns::type_a).a("grinder.local", grinder);
  const auto whole = m.bytes();
  for (std::size_t size = 0; size < whole.size(); ++size)
    CHECK(!asked_in(whole.first(size)));
  message two;
  two.a("grinder.local", grinder).a("kettle.local", other);
  CHECK(asked_in(two.bytes().first(two.bytes().size() - 1)) == grinder);
}

TEST_CASE("mdns-browse: news that nobody takes is due, and the next question is not") {
  instant now = instant{} + seconds(1000);
  mdns::browse_table<> table({.seed = {1, 2}, .type = "_ipp._tcp"}, now);
  std::byte out[1472];
  now = table.next_question(now);
  CHECK(table.next_news(now) == instant::max());
  CHECK(table.write_question(out, now) > 0);
  message m;
  m.ptr(instance("Laser"))
      .srv(instance("Laser"), "printer.local", 631)
      .a("printer.local", grinder, 60);
  table.heard(m.bytes(), io::ipv6_address::mapped(grinder), now);
  CHECK(table.next_news(now) == now);
  CHECK(table.next_question(now) > now);
  CHECK(table.next_due(now) == now);
  REQUIRE(table.take_news(now).has_value());
  // Nobody has to look for the first half of its address' time, and then before that runs out.
  CHECK(table.next_news(now) > now + seconds(30));
  const instant end = now + seconds(60);
  std::optional<mdns::service_news> gone;
  for (int looks = 0; !gone; ++looks) {
    REQUIRE(looks < 5);
    REQUIRE(table.next_news(now) > now);
    now = table.next_news(now);
    gone = table.take_news(now);
  }
  CHECK(now == end);
  CHECK(gone->what == mdns::service_change::gone);
}

TEST_CASE("mdns-browse: asked anew, the type is asked for as at the start") {
  instant now = instant{} + seconds(1000);
  mdns::browse_table<> table({.seed = {1, 2}, .type = "_ipp._tcp"}, now);
  std::byte out[1472];
  const auto pause = [&] {
    const instant before = now;
    now = table.next_question(now);
    CHECK(table.write_question(out, now) > 0);
    return now - before;
  };
  for (int i = 0; i < 12; ++i)
    (void)pause();
  CHECK(pause() > seconds(1000));
  table.ask_anew(now);
  const auto first = pause();
  CHECK(first >= milliseconds(20));
  CHECK(first <= milliseconds(120));
  const auto second = pause();
  CHECK(second >= seconds(1));
  CHECK(second < seconds(2));
  CHECK(pause() >= seconds(2));
}
