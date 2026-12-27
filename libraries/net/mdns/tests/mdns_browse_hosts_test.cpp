// mdns::browse_table (vtr/mdns/browse.hpp): what services share, their host and who sent them. One
// question for one name, all addresses of a host, and whose turn it is.
#include "browse_follower.hpp"

#include <set>
#include <string>

using namespace vtr;
using namespace vtr::time;
using namespace browse_test;
using mdns::service_change;

namespace {

mdns::browse_config both(bool texts = false) {
  return {.seed = {1, 2}, .type = "_ipp._tcp", .ipv6 = true, .texts = texts};
}
constexpr auto near_by = io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 0x11);
constexpr auto wide = io::ipv6_address::from_groups(0x2001, 0xdb8, 0, 0, 0, 0, 0, 0x11);

// The addresses that a view of the one service shows, leaving ones with a minus sign.
template <class Table>
std::multiset<std::string> addresses(Table& table, instant now) {
  std::multiset<std::string> out;
  table.each_note([&](const mdns::no_note& note) {
    if (const auto s = table.view(note, now))
      s->each_address([&](const io::ipv6_address& a, bool leaving) {
        char text[64];
        const std::size_t n = a.is_v4_mapped() ? io::format(a.v4(), text) : io::format(a, text);
        out.insert((leaving ? "-" : "") + std::string(text, n));
      });
  });
  return out;
}

} // namespace

TEST_CASE("mdns-browse: one question for a host, however many services are there (RFC 6762 5.2)") {
  follower f(mdns::no_limit);
  message m;
  for (int i = 0; i < 50; ++i) {
    const dns::name one = instance("Queue " + std::to_string(i));
    m.ptr(one).srv(one, "cups.local", 631);
  }
  f.hear(m);
  const instant heard = f.now;
  f.run(seconds(10));
  const auto asked = f.times(named("cups.local"), dns::type_a, heard);
  REQUIRE(asked.size() == 4); // at once, and after 1, 3 and 7 seconds
  for (std::size_t i = 1; i < asked.size(); ++i)
    CHECK_EQ(asked[i] - asked[i - 1], std::int64_t{1000} << (i - 1));
  f.hear(message().a("cups.local", laser));
  CHECK_EQ(f.news.size(), 50u);
}

TEST_CASE("mdns-browse: after a jump of time a record is asked for once, not for each question "
          "that was missed") {
  follower f;
  f.hear(message().printer("Laser", "printer.local", laser));
  const instant heard = f.now;
  f.run(seconds(90)); // of 120: before the first
  f.now = heard + seconds(119);
  f.work();
  for (const auto& [name, type] : {std::pair{instance("Laser"), dns::type_srv},
                                   std::pair{named("printer.local"), dns::type_a}})
    CHECK_EQ(f.times(name, type, heard).size(), 1u);
}

TEST_CASE("mdns-browse: a stranger's many names do not hold back the first question of another") {
  // After 1 s most of them wait for their first question, after 30 s for repeated ones.
  for (const int after : {1, 30}) {
    follower f(mdns::no_limit);
    message m;
    for (int i = 0; i < 100; ++i)
      m.ptr(instance("Fake " + std::to_string(i)));
    f.hear(m, 66);
    f.run(seconds(after));
    const dns::name real = instance("Real");
    f.hear(message().ptr(real), 7);
    const instant heard = f.now;
    f.run(seconds(2));
    const auto asked = f.times(real, dns::type_srv, heard);
    REQUIRE(!asked.empty());
    CHECK(asked[0] <= 120 + 2 * 167);
  }
}

TEST_CASE("mdns-browse: sources that send at the same time have their questions in turn") {
  follower f(mdns::no_limit);
  for (std::uint32_t from = 1; from <= 3; ++from) {
    message m;
    for (int i = 0; i < 20; ++i)
      m.ptr(instance(std::to_string(from) + " " + std::to_string(i)));
    f.hear(m, from);
  }
  f.run(milliseconds(120)); // each name has a delay of its own: from now on all are due
  const instant due = f.now;
  f.run(seconds(3));
  int asked[4]{};
  for (const auto& q : f.questions)
    for (const auto& one : q.message.questions)
      if (one.type == dns::type_srv && q.at > due)
        ++asked[one.qname.bytes[1] - '0'];
  CHECK(asked[1] >= 5);
  CHECK(std::abs(asked[1] - asked[2]) <= 1);
  CHECK(std::abs(asked[1] - asked[3]) <= 1);
}

TEST_CASE("mdns-browse: a known service that is announced with port 0 is gone, and nothing about "
          "it is asked for (RFC 6763 8)") {
  follower f;
  f.hear(message().printer("Laser", "printer.local", laser));
  f.run(seconds(5));
  f.hear(message().srv(instance("Laser"), "printer.local", 0));
  REQUIRE(f.news.size() == 2);
  CHECK(f.news[1].what == service_change::gone);
  const instant away = f.now;
  f.run(seconds(3600));
  CHECK_EQ(f.times(instance("Laser"), dns::type_srv, away).size(), 0u);
  CHECK_EQ(f.times(named("printer.local"), dns::type_a, away).size(), 0u);
  f.hear(message().srv(instance("Laser"), "printer.local", 631).a("printer.local", laser));
  REQUIRE(f.news.size() == 3);
  CHECK(f.news[2].what == service_change::came);
}

TEST_CASE("mdns-browse: a name that is only kept, with port 0, is never asked for (RFC 6763 8)") {
  follower f(both(true));
  const dns::name flagship = instance("Laser");
  f.hear(message().ptr(flagship).srv(flagship, "printer.local", 0));
  f.run(seconds(3600));
  CHECK_EQ(f.times(flagship, dns::type_srv, instant{}).size(), 0u);
  CHECK_EQ(f.times(flagship, dns::type_txt, instant{}).size(), 0u);
  CHECK_EQ(f.times(named("printer.local"), dns::type_a, instant{}).size(), 0u);
  CHECK_EQ(f.news.size(), 0u);
}

TEST_CASE("mdns-browse6: a host with an address of its link alone is asked twice for the others") {
  constexpr auto by_itself = io::ipv4_address::from_octets(169, 254, 3, 4);
  for (const bool four : {false, true}) {
    follower f(both());
    const dns::name one = instance("Laser");
    message m;
    m.ptr(one).srv(one, "printer.local", 631);
    if (four)
      m.a("printer.local", by_itself);
    else
      m.aaaa("printer.local", near_by);
    f.hear(m);
    const instant heard = f.now;
    REQUIRE(f.news.size() == 1); // it is told of at once
    f.run(seconds(60));
    CHECK_EQ(f.times(named("printer.local"), dns::type_a, heard).size(), 2u);
    CHECK_EQ(f.times(named("printer.local"), dns::type_aaaa, heard).size(), 2u);
    f.hear(message().aaaa("printer.local", wide));
    REQUIRE(f.news.size() == 2);
    CHECK(f.news[1].what == service_change::moved);
    CHECK(f.news[1].address6 == wide);
  }
}

TEST_CASE("mdns-browse6: all addresses of a host are kept, and each ends in its time") {
  follower f(both());
  const auto docker = io::ipv4_address::from_octets(172, 17, 0, 1);
  f.hear(message()
             .printer("Laser", "printer.local", docker)
             .a("printer.local", laser, 60)
             .aaaa("printer.local", near_by)
             .aaaa("printer.local", wide));
  CHECK((addresses(f.table, f.now) ==
         std::multiset<std::string>{"10.0.0.11", "172.17.0.1", "2001:db8::11", "fe80::11"}));
  // With the cache-flush bit, one message has all of a kind: the others have a second left.
  f.now = f.now + seconds(5);
  f.hear(message().a("printer.local", laser));
  CHECK((addresses(f.table, f.now) ==
         std::multiset<std::string>{"-172.17.0.1", "10.0.0.11", "2001:db8::11", "fe80::11"}));
  CHECK(f.news.back().address == laser);
  f.run(milliseconds(1001));
  CHECK((addresses(f.table, f.now) ==
         std::multiset<std::string>{"10.0.0.11", "2001:db8::11", "fe80::11"}));
  // Without the bit they are held side by side.
  f.hear(message().a("printer.local", other, 120, shared));
  CHECK_EQ(addresses(f.table, f.now).size(), 4u);
}

TEST_CASE("mdns-browse: a limit is a bound for the addresses of a host as well") {
  follower f(4);
  message m;
  m.printer("Laser", "printer.local", laser);
  for (std::uint32_t i = 0; i < 100; ++i)
    m.a("printer.local", io::ipv4_address{0x0a010000 + i});
  f.hear(m);
  CHECK_EQ(addresses(f.table, f.now).size(), f.table.most_addresses);
}

TEST_CASE("mdns-browse: a limit is for whoever comes, until another needs a place") {
  follower f(4);
  for (int i = 0; i < 4; ++i)
    f.hear(message().printer("Queue " + std::to_string(i), "cups.local", laser), 1);
  CHECK_EQ(f.news.size(), 4u);
  CHECK_EQ(f.table.stats().left_out, 0u);
  // Another source gets a place, and a second; then each has its half.
  f.hear(message().printer("Fax", "fax.local", other), 2);
  REQUIRE(f.news.size() == 6);
  std::set<std::string> there;
  const auto count = [&] {
    there.clear();
    for (const auto& n : f.news)
      if (n.what == service_change::gone)
        there.erase(n.name);
      else
        there.insert(n.name);
    return there.size();
  };
  CHECK_EQ(count(), 4u);
  CHECK(there.contains("Fax"));
  f.hear(message().printer("Fax 2", "fax.local", other), 2);
  f.hear(message().printer("Fax 3", "fax.local", other), 2);
  CHECK_EQ(count(), 4u);
  CHECK((there == std::set<std::string>{"Queue 0", "Queue 1", "Fax", "Fax 2"}));
  CHECK_EQ(f.table.stats().left_out, 1u);
}

TEST_CASE("mdns-browse: several types are followed by one table, each with its own questions") {
  constexpr const char *ipps = "_ipps._tcp.local", *ipp = "_ipp._tcp.local";
  follower f(mdns::browse_config{.seed = {1, 2},
                                 .type = mdns::service_types{{"_ipp._tcp", "_ipps._tcp"}}});
  f.run(milliseconds(500));
  CHECK_EQ(f.times(named(ipp), dns::type_ptr, instant{}).size(), 1u);
  CHECK_EQ(f.times(named(ipps), dns::type_ptr, instant{}).size(), 1u);
  const dns::name plain = instance("Laser", ipp), safe = instance("Laser", ipps);
  f.hear(message()
             .ptr(plain, 4500, ipp)
             .ptr(safe, 4500, ipps)
             .srv(plain, "printer.local", 631)
             .srv(safe, "printer.local", 443)
             .a("printer.local", laser));
  REQUIRE(f.news.size() == 2);
  CHECK_EQ(f.news[0].port, 631);
  CHECK_EQ(f.news[1].port, 443);
  // A name of one type under the pointer of the other is none.
  f.hear(message().ptr(instance("Trick", ipps), 4500, ipp));
  CHECK_EQ(f.table.known(), 2u);
  // Another host's question for one type puts off that one alone.
  const instant before = f.now;
  message q(0);
  q.question(named(ipp), dns::type_ptr)
      .record(named(ipp), dns::type_ptr, shared, 4500,
              std::as_bytes(std::span(plain.bytes, plain.size)));
  f.hear(q);
  f.run(seconds(1));
  CHECK_EQ(f.times(named(ipp), dns::type_ptr, before).size(), 0u);
  CHECK_EQ(f.times(named(ipps), dns::type_ptr, before).size(), 1u);
}

TEST_CASE("mdns-browse: names in a hash tree are found while others come and go") {
  follower f(mdns::no_limit);
  std::set<int> there;
  std::uint32_t luck = 1;
  for (int round = 0; round < 3000; ++round) {
    luck = luck * 1103515245u + 12345u;
    const int i = static_cast<int>(luck >> 16) % 200;
    if (there.erase(i) != 0) {
      f.hear(message().ptr(instance("P" + std::to_string(i)), 0));
      f.run(milliseconds(1001));
    } else {
      there.insert(i);
      f.hear(message().ptr(instance("p" + std::to_string(i)))); // the same in the other case
    }
    REQUIRE(f.table.known() == there.size());
  }
  CHECK(there.size() > 50);
}
