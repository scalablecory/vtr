// mdns::browse_table (vtr/mdns/browse.hpp): when it asks and with which known answers (RFC
// 6762 5.2, 7.1 to 7.3), what it tells of services that come, move and go (10.1, 10.2), and
// what strangers cannot make it do.
#include "browse_follower.hpp"

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

using namespace vtr;
using namespace vtr::time;
using namespace browse_test;
using mdns::service_change;

TEST_CASE("mdns-browse: a type that is none is refused with its reason") {
  for (const char* type : {"ipp", "_ipp", "_ipp._tcp.local", "_ipp._sctp", ""}) {
    bool refused = false;
    try {
      mdns::browse_table<> t({.seed = {1, 2}, .type = type}, instant{});
    } catch (const vtr::invalid_argument& e) {
      refused = e.is(mdns::text_error::service_type);
    }
    CHECK(refused);
  }
  int refused = 0;
  try {
    mdns::browse_table<> t({.seed = {1, 2}}, instant{});
  } catch (const vtr::invalid_argument&) {
    ++refused;
  }
  try {
    mdns::browse_table<> t({.seed = {1, 2}, .type = "_ipp._tcp", .most = 0}, instant{});
  } catch (const vtr::invalid_argument&) {
    ++refused;
  }
  CHECK_EQ(refused, 2);
}

TEST_CASE("mdns-browse: the type is asked for after 20 to 120 ms, a second later, then after "
          "twice the pause, up to an hour (RFC 6762 5.2)") {
  std::int64_t least = 1000, most = 0;
  for (std::uint64_t seed = 1; seed <= 200; ++seed) {
    follower f(32, seed);
    const instant start = f.now;
    f.run(milliseconds(500));
    REQUIRE(f.questions.size() == 1);
    const std::int64_t at = (f.questions[0].at - start).count_ms();
    least = std::min(least, at);
    most = std::max(most, at);
  }
  CHECK(least >= 20 && least < 30);
  CHECK(most <= 120 && most > 110);

  follower f;
  f.run(seconds(86400));
  const auto t = f.times(type_name, dns::type_ptr, f.questions.at(0).at);
  std::vector<std::int64_t> want{0};
  for (std::int64_t pause = 1000; want.size() < t.size();
       pause = std::min<std::int64_t>(pause * 2, 3600000))
    want.push_back(want.back() + pause);
  CHECK(t == want);
  CHECK_EQ(t.size(), 35u); // 12 while the pause grows, then one in an hour
  CHECK_EQ(f.wakeups, 35); // nothing else wakes it
  CHECK_EQ(f.questions[0].message.head.flags, 0);
  CHECK_EQ(f.questions[0].message.questions.at(0).qclass, dns::class_in);
}

TEST_CASE("mdns-browse: a service whose records come together is told of once, whole") {
  // In the usual order, and with each record before the one that it is found by.
  for (const bool backwards : {false, true}) {
    follower f;
    message m;
    const auto name = instance("Laser. 2nd floor");
    if (backwards)
      m.a("printer.local", laser).srv(name, "printer.local", 631).ptr(name);
    else
      m.printer("Laser. 2nd floor", "printer.local", laser);
    f.hear(m);
    REQUIRE(f.news.size() == 1);
    CHECK(f.news[0].what == service_change::came);
    CHECK_EQ(std::string(f.news[0].name), "Laser. 2nd floor");
    CHECK_EQ(std::string(f.news[0].label()), "Laser. 2nd floor");
    CHECK_EQ(std::string(f.news[0].host), "printer.local");
    CHECK(f.news[0].address == laser);
    CHECK_EQ(f.news[0].port, 631);
    f.hear(m); // announced again
    f.run(seconds(60));
    CHECK_EQ(f.news.size(), 1u);
    // Nothing was missing: only the type was asked for.
    for (const auto& q : f.questions)
      CHECK_EQ(q.message.questions.size(), 1u);
  }
}

TEST_CASE("mdns-browse: a part that did not come is asked for, after growing pauses") {
  follower f;
  const instant start = f.now;
  const auto name = instance("Laser");
  f.hear(message().ptr(name));
  CHECK_EQ(f.news.size(), 0u);
  f.run(seconds(10));
  const auto srv = f.times(name, dns::type_srv, start);
  REQUIRE(srv.size() == 4);
  CHECK(srv[0] >= 20 && srv[0] <= 120);
  CHECK_EQ(srv[1] - srv[0], 1000);
  CHECK_EQ(srv[2] - srv[1], 2000);
  CHECK_EQ(srv[3] - srv[2], 4000);
  f.hear(message().srv(name, "printer.local", 631));
  CHECK_EQ(f.news.size(), 0u);
  const instant located = f.now;
  f.run(seconds(20));
  CHECK_EQ(f.times(name, dns::type_srv, located).size(), 0u);
  CHECK(f.times(named("printer.local"), dns::type_a, located).size() >= 1);
  f.hear(message().a("printer.local", laser));
  REQUIRE(f.news.size() == 1);
  const instant whole = f.now;
  f.run(seconds(60));
  CHECK_EQ(f.times(named("printer.local"), dns::type_a, whole).size(), 0u);
}

TEST_CASE("mdns-browse: a second service of a known host is whole without its address") {
  follower f;
  f.hear(message().printer("Laser", "printer.local", laser));
  f.hear(message().ptr(instance("Fax")).srv(instance("Fax"), "PRINTER.local", 515));
  REQUIRE(f.news.size() == 2);
  CHECK(f.news[1].address == laser);
  CHECK_EQ(f.news[1].port, 515);
}

TEST_CASE("mdns-browse: what is known goes with the question while half of its time is left "
          "(RFC 6762 7.1)") {
  follower f;
  f.run(milliseconds(500));
  f.hear(message().ptr(instance("Laser"), 100));
  f.hear(message().ptr(instance("Fax"), 4500));
  const instant heard = f.now;
  f.run(seconds(79));
  std::size_t with_both = 0, with_one = 0;
  for (const auto& q : f.questions) {
    if (q.at < heard || q.message.count(type_name, dns::type_ptr) == 0)
      continue;
    const std::int64_t age = (q.at - heard).count_ms();
    CHECK_EQ(q.message.known.size(), age <= 50000 ? 2u : 1u);
    ++(age <= 50000 ? with_both : with_one);
    const auto& fax = q.message.known.back();
    CHECK(equal(fax.rname, type_name));
    CHECK_EQ(fax.ttl, static_cast<std::uint32_t>((4500000 - age) / 1000));
    CHECK_EQ(fax.rclass, dns::class_in);
  }
  CHECK(with_both >= 4);
  CHECK(with_one >= 1);
}

TEST_CASE("mdns-browse: what lives for less than a second more is no known answer: with a TTL of 0 "
          "it would be a goodbye") {
  for (const std::uint32_t ttl : {1u, 2u}) {
    follower f;
    f.hear(message().ptr(instance("Laser"), ttl));
    f.run(milliseconds(150)); // the first question for the type
    REQUIRE(f.questions.size() >= 1);
    const auto& known = f.questions.front().message.known;
    CHECK_EQ(known.size(), ttl - 1);
    if (!known.empty())
      CHECK_EQ(known.front().ttl, 1u);
  }
}

TEST_CASE("mdns-browse: known answers that do not fit follow at once, the question marked as "
          "truncated (RFC 6762 7.2)") {
  follower f;
  f.room = 512;
  for (int i = 0; i < 16; ++i)
    f.hear(message().ptr(instance("A printer with a rather long name, " + std::to_string(i))));
  f.questions.clear();
  f.run(milliseconds(130)); // the first question for the type
  std::vector<asked> parts;
  for (const auto& q : f.questions)
    if (q.message.count(type_name, dns::type_ptr) > 0 || !q.message.known.empty())
      parts.push_back(q.message);
  REQUIRE(parts.size() >= 3);
  std::vector<std::string> names;
  for (std::size_t i = 0; i < parts.size(); ++i) {
    CHECK_EQ(parts[i].head.flags, i + 1 < parts.size() ? 0x0200 : 0);
    if (i > 0)
      CHECK_EQ(parts[i].questions.size(), 0u);
    for (const auto& k : parts[i].known)
      names.emplace_back(reinterpret_cast<const char*>(k.rdata.data()), k.rdata.size());
  }
  CHECK_EQ(names.size(), 16u);
  std::sort(names.begin(), names.end());
  CHECK(std::adjacent_find(names.begin(), names.end()) == names.end());
}

TEST_CASE("mdns-browse: a question that another host has just asked is not asked again, unless "
          "its asker knows more than we do (RFC 6762 7.3)") {
  const auto first_question_after = [](message m) {
    follower f;
    f.hear(message().ptr(instance("Laser")));
    f.questions.clear();
    const instant start = f.now;
    f.hear(m);
    f.run(seconds(3));
    CHECK_EQ(f.table.stats().suppressed,
             f.times(type_name, dns::type_ptr, start).at(0) >= 1000 ? 1u : 0u);
    return f.times(type_name, dns::type_ptr, start).at(0);
  };
  const auto question = [](std::uint16_t flags = 0, std::uint16_t cls = shared) {
    return message(flags).question(type_name, dns::type_ptr, cls);
  };
  CHECK_EQ(first_question_after(question()), 1000);
  CHECK_EQ(first_question_after(question().ptr(instance("Laser"))), 1000);
  CHECK(first_question_after(question().ptr(instance("Fax"))) <= 120);
  CHECK(first_question_after(question(0, unique)) <= 120); // answered to its asker alone
  CHECK(first_question_after(question(0x0200)) <= 120);    // more known answers follow
  CHECK(first_question_after(message(0).question(named("_http._tcp.local"), dns::type_ptr)) <= 120);
  CHECK(first_question_after(message(0).question(type_name, dns::type_srv)) <= 120);
}

TEST_CASE("mdns-browse: a question of another host does not put off one that is minutes away") {
  follower f;
  f.run(seconds(100));
  const instant before = f.now;
  const instant due = f.table.next_due(f.now);
  REQUIRE(due - before > seconds(1));
  f.hear(message(0).question(type_name, dns::type_ptr));
  CHECK(f.table.next_due(f.now) == due);
  CHECK_EQ(f.table.stats().suppressed, 0u);
}

TEST_CASE("mdns-browse: a printer that falls silent is asked four times and is gone when its "
          "time is over (RFC 6762 5.2)") {
  follower f;
  f.hear(message().printer("Laser", "printer.local", laser));
  const instant heard = f.now;
  f.run(seconds(200));
  for (const auto& t : {f.times(instance("Laser"), dns::type_srv, heard),
                        f.times(named("printer.local"), dns::type_a, heard)}) {
    REQUIRE(t.size() >= 4);
    const std::int64_t want[4] = {96000, 102000, 108000, 114000}; // 80, 85, 90, 95 % of 120 s
    for (int i = 0; i < 4; ++i)
      CHECK(t[i] >= want[i] && t[i] <= want[i] + 2400);
  }
  REQUIRE(f.news.size() == 2);
  CHECK(f.news[1].what == service_change::gone);
  CHECK(f.news[1].address == laser);
  CHECK_EQ(f.news[1].port, 631);
  CHECK_EQ(std::string(f.news[1].name), "Laser");
  CHECK_EQ((f.news_at[1] - heard).count_ms(), 120000);
  // Its pointer lives for 75 minutes: when it is plugged in again, its host's records do.
  f.hear(message().srv(instance("Laser"), "printer.local", 631).a("printer.local", laser));
  REQUIRE(f.news.size() == 3);
  CHECK(f.news[2].what == service_change::came);
}

TEST_CASE("mdns-browse: a printer that answers is asked again after each life, and stays") {
  follower f;
  f.hear(message().printer("Laser", "printer.local", laser));
  std::size_t answered = 0;
  for (int i = 0; i < 1000; ++i) {
    const std::size_t before = f.questions.size();
    f.run(seconds(10));
    for (std::size_t q = before; q < f.questions.size(); ++q)
      if (f.questions[q].message.count(named("printer.local"), dns::type_a) > 0) {
        f.hear(message().srv(instance("Laser"), "printer.local", 631).a("printer.local", laser));
        ++answered;
        break;
      }
    if (f.questions.back().message.count(type_name, dns::type_ptr) > 0)
      f.hear(message().ptr(instance("Laser")));
  }
  CHECK(answered >= 80 && answered <= 105); // once in 96 s or a little more, for 10,000 s
  CHECK_EQ(f.news.size(), 1u);
}

TEST_CASE("mdns-browse: a record of a short life is asked for once, a very short one never") {
  follower f;
  const auto one = instance("One"), none = instance("None");
  f.hear(message().ptr(one).srv(one, "one.local", 1).a("one.local", laser, 20));
  f.hear(message().ptr(none).srv(none, "none.local", 1).a("none.local", other, 9));
  const instant heard = f.now;
  f.run(milliseconds(8990));
  CHECK_EQ(f.times(named("none.local"), dns::type_a, heard).size(), 0u);
  f.run(milliseconds(11000));
  CHECK_EQ(f.times(named("one.local"), dns::type_a, heard).size(), 1u);
}

TEST_CASE("mdns-browse: a goodbye is believed after a second, unless the service is announced "
          "again in it (RFC 6762 10.1)") {
  for (const bool rescued : {false, true}) {
    follower f;
    f.hear(message().printer("Laser", "printer.local", laser));
    f.run(seconds(5));
    const instant said = f.now;
    f.hear(message().ptr(instance("Laser"), 0));
    CHECK_EQ(f.news.size(), 1u);
    f.run(milliseconds(500));
    if (rescued)
      f.hear(message().ptr(instance("Laser")));
    f.run(milliseconds(600));
    if (rescued) {
      CHECK_EQ(f.news.size(), 1u);
      continue;
    }
    REQUIRE(f.news.size() == 2);
    CHECK(f.news[1].what == service_change::gone);
    CHECK_EQ((f.news_at[1] - said).count_ms(), 1000);
    f.run(seconds(1));
    CHECK_EQ(f.table.known(), 0u);
    CHECK_EQ(f.blocks, 0);
  }
}

TEST_CASE("mdns-browse: another host, port or address replaces the old one with the cache-flush "
          "bit alone, and is told of once (RFC 6762 10.2)") {
  const auto name = instance("Laser");
  const auto after = [&](message m, duration wait = seconds(5), std::uint32_t from = 11) {
    follower f;
    f.hear(message().printer("Laser", "printer.local", laser));
    f.run(wait);
    f.hear(m, from);
    f.run(seconds(3));
    f.news.erase(f.news.begin());
    return f.news;
  };
  auto n = after(message().srv(name, "printer.local", 632));
  REQUIRE(n.size() == 1);
  CHECK(n[0].what == service_change::moved);
  CHECK_EQ(n[0].port, 632);
  n = after(message().a("printer.local", other));
  REQUIRE(n.size() == 1);
  CHECK(n[0].what == service_change::moved);
  CHECK(n[0].address == other);
  n = after(message().srv(name, "desk.local", 631).a("desk.local", other));
  REQUIRE(n.size() == 1);
  CHECK(n[0].what == service_change::moved);
  CHECK_EQ(std::string(n[0].host), "desk.local");
  CHECK(n[0].address == other);

  CHECK_EQ(after(message().srv(name, "printer.local", 632, 120, shared)).size(), 0u);
  CHECK_EQ(after(message().a("printer.local", other, 120, shared)).size(), 0u);
  // One of the same second belongs to the same set of records, unless the neighbor itself says it.
  CHECK_EQ(after(message().srv(name, "printer.local", 632), milliseconds(900), 12).size(), 0u);
  CHECK_EQ(after(message().srv(name, "printer.local", 632), milliseconds(900), 11).size(), 1u);
  CHECK_EQ(after(message().a("printer.local", other), milliseconds(900)).size(), 0u);
  // The end of a record that we do not hold is not the end of ours.
  CHECK_EQ(after(message().srv(name, "printer.local", 632, 0)).size(), 0u);
  CHECK_EQ(after(message().a("printer.local", other, 0)).size(), 0u);
}

TEST_CASE("mdns-browse: a move to a host without a known address is an end and a beginning") {
  follower f;
  f.hear(message().printer("Laser", "printer.local", laser));
  f.run(seconds(5));
  f.hear(message().srv(instance("Laser"), "desk.local", 700));
  REQUIRE(f.news.size() == 2);
  CHECK(f.news[1].what == service_change::gone);
  CHECK_EQ(f.news[1].port, 631);
  f.hear(message().a("desk.local", other));
  REQUIRE(f.news.size() == 3);
  CHECK(f.news[2].what == service_change::came);
  CHECK_EQ(f.news[2].port, 700);
}

TEST_CASE("mdns-browse: a host with two addresses does not move with each message") {
  follower f;
  const auto say = [&](io::ipv4_address one, io::ipv4_address two) {
    f.hear(message().printer("Laser", "printer.local", one).a("printer.local", two));
    f.run(seconds(5));
  };
  say(laser, other);
  say(other, laser);
  say(laser, other);
  REQUIRE(f.news.size() == 1);
  CHECK(f.news[0].address == laser);
}

TEST_CASE("mdns-browse: records of other names, classes and addresses that no host has are "
          "passed over") {
  follower f;
  const auto name = instance("Laser");
  f.hear(message().ptr(instance("Web", "_http._tcp.local"), 4500, "_http._tcp.local"));
  f.hear(message().ptr(instance("Web", "_http._tcp.local"))); // not a name of the type
  f.hear(message().ptr(type_name));
  CHECK_EQ(f.table.known(), 0u);
  f.hear(message().ptr(name).srv(name, "", 631)); // the root: not here (RFC 2782)
  CHECK_EQ(f.table.known(), 1u);
  f.hear(message().srv(name, "printer.local", 631, 120, 0x8003));
  f.hear(message().a("printer.local", laser));
  CHECK_EQ(f.news.size(), 0u);
  f.hear(message().srv(name, "printer.local", 631));
  for (const auto bad :
       {io::ipv4_address::any(), io::ipv4_address::broadcast(),
        io::ipv4_address::from_octets(224, 0, 0, 251), io::ipv4_address::from_octets(127, 0, 0, 1)})
    f.hear(message().a("printer.local", bad));
  CHECK_EQ(f.news.size(), 0u);
  f.hear(message().a("printer.local", laser));
  CHECK_EQ(f.news.size(), 1u);
}

TEST_CASE("mdns-browse: a name in a record's data that ends before the data, or after, is none") {
  const dns::name name = instance("Laser"), host = named("printer.local");
  std::array<std::byte, 300> pointer{}, place{};
  std::memcpy(pointer.data(), name.bytes, name.size);
  store_be16(place.data() + 4, 631);
  std::memcpy(place.data() + 6, host.bytes, host.size);
  for (const std::size_t off : {std::size_t(-1), std::size_t{0}, std::size_t{1}}) {
    follower f;
    // The record behind it begins with a zero, which would end the name that is cut off.
    f.hear(message()
               .record(type_name, dns::type_ptr, shared, 4500,
                       std::span(pointer).first(name.size + off))
               .a("", laser));
    CHECK_EQ(f.table.known(), off == 0 ? 1u : 0u);
    f.hear(message().ptr(name).a("printer.local", laser));
    f.hear(
        message()
            .record(name, dns::type_srv, unique, 120, std::span(place).first(6 + host.size + off))
            .a("", laser)
            .a("printer.local", laser));
    CHECK_EQ(f.news.size(), off == 0 ? 1u : 0u);
  }
}

TEST_CASE("mdns-browse: a service at the root is not here, whatever address the root has") {
  follower f;
  const dns::name name = instance("Laser");
  f.hear(message().ptr(name).srv(name, "", 631).a("", laser)); // (RFC 2782)
  f.run(time::seconds(2));
  CHECK_EQ(f.news.size(), 0u);
  f.hear(message().srv(name, "printer.local", 631).a("printer.local", laser));
  CHECK_EQ(f.news.size(), 1u);
}

TEST_CASE("mdns-browse: a question that finds no room in a small message leaves the others in it") {
  // Two for the longest name take 530 bytes, of the 600 that a driver is to give.
  follower f(mdns::browse_config{.seed = {1, 2}, .type = "_ipp._tcp", .most = 8, .ipv6 = true});
  f.room = 512;
  std::string longest;
  for (int i = 0; i < 3; ++i)
    longest += std::string(63, 'x') + ".";
  longest += std::string(55, 'x') + ".local";
  REQUIRE(named(longest.c_str()).size == 255);
  const dns::name name = instance("Laser");
  f.hear(message().ptr(name).srv(name, longest.c_str(), 631));
  const time::instant heard = f.now;
  f.run(time::milliseconds(900));
  CHECK_EQ(f.times(named(longest.c_str()), dns::type_a, heard).size(), 1u);
}

TEST_CASE("mdns-browse: a flood from one source takes its own places again, and a known service "
          "stays") {
  follower f(8);
  f.hear(message().printer("Laser", "printer.local", laser));
  for (std::uint32_t i = 0; i < 10000; ++i) {
    f.hear(message().ptr(instance("Fake " + std::to_string(i))), 66);
    REQUIRE(f.table.known() <= 8);
    REQUIRE(f.blocks <= 8 + 4); // a host with its address, and two sources
  }
  f.hear(message().printer("Fax", "fax.local", other), 12); // there is room for another
  REQUIRE(f.news.size() == 2);
  CHECK_EQ(std::string(f.news[1].name), "Fax");
  CHECK_EQ(f.table.known(), 8u);
  CHECK_EQ(f.table.stats().pushed_out, 9994u); // its own older inventions, and one for the fax

  // Complete ones are not pushed out by their own source.
  follower g(8);
  for (std::uint32_t i = 0; i < 100; ++i) {
    const std::string n = std::to_string(i);
    g.hear(message().printer("Real " + n, "printer.local", laser), 66);
  }
  CHECK_EQ(g.news.size(), 8u);
  CHECK_EQ(g.table.stats().left_out, 92u);
}

TEST_CASE("mdns-browse: when many sources fill the places, a new service takes that of the one "
          "that has been incomplete the longest") {
  follower f(4);
  f.hear(message().printer("Laser", "printer.local", laser), 1);
  for (std::uint32_t i = 2; i < 5; ++i) {
    f.hear(message().ptr(instance("Half " + std::to_string(i))), i);
    f.run(milliseconds(10));
  }
  CHECK_EQ(f.table.known(), 4u);
  f.hear(message().printer("Fax", "fax.local", other), 9);
  CHECK_EQ(f.news.size(), 2u);
  CHECK_EQ(f.table.known(), 4u);
  // "Half 2" is out: its records find nobody. "Half 3" is in.
  const auto complete = [](const char* name) {
    return message().srv(instance(name), "fax.local", 5);
  };
  auto two = complete("Half 2"), three = complete("Half 3");
  f.hear(two);
  CHECK_EQ(f.news.size(), 2u);
  f.hear(three);
  CHECK_EQ(f.news.size(), 3u);
}

TEST_CASE("mdns-browse: a service that the program must still hear the end of is not pushed "
          "out") {
  follower f(2);
  f.hear(message().printer("Laser", "printer.local", laser), 1);
  // The program does not look for a while; the address runs out meanwhile.
  const instant later = f.now + seconds(130);
  auto fax = message().printer("Fax", "fax.local", other);
  auto third = message().printer("Third", "third.local", other);
  f.table.heard(fax.bytes(), source(2), later);
  f.table.heard(third.bytes(), source(3), later);
  CHECK_EQ(f.table.stats().left_out, 1u);
  f.now = later;
  f.work();
  REQUIRE(f.news.size() == 3);
  CHECK(f.news[1].what == service_change::gone);
  CHECK_EQ(std::string(f.news[1].name), "Laser");
}

TEST_CASE("mdns-browse: a complete service that the program is yet to be told of is not pushed "
          "out") {
  follower f(2);
  for (std::uint32_t i = 1; i <= 3; ++i) {
    auto one = message().printer("P" + std::to_string(i), "printer.local", laser);
    f.table.heard(one.bytes(), source(i), f.now);
  }
  CHECK_EQ(f.table.stats().left_out, 1u);
  f.work();
  REQUIRE(f.news.size() == 2);
  CHECK_EQ(std::string(f.news[0].name), "P1");
  CHECK_EQ(std::string(f.news[1].name), "P2");
}

TEST_CASE("mdns-browse: questions about invented services go out at six a second at most") {
  follower f(32);
  for (int s = 0; s < 60; ++s)
    for (std::uint32_t i = 0; i < 50; ++i) {
      f.hear(message().ptr(instance("Fake " + std::to_string(s * 50 + i))), i);
      f.run(milliseconds(20));
    }
  std::size_t missing = 0, worst = 0;
  std::vector<instant> at;
  for (const auto& q : f.questions)
    for (const auto& one : q.message.questions)
      if (one.type != dns::type_ptr) {
        ++missing;
        at.push_back(q.at);
        const auto recent =
            std::count_if(at.begin(), at.end(), [&](instant t) { return q.at - t < seconds(1); });
        worst = std::max(worst, static_cast<std::size_t>(recent));
      }
  CHECK(missing > 300);
  CHECK(missing <= 6 * 60 + 6);
  CHECK(worst <= 12); // six saved up, and the six of the second
}

TEST_CASE("mdns-browse: without memory a service is left out, and found later") {
  follower f;
  f.refuse = true;
  f.hear(message().printer("Laser", "printer.local", laser));
  CHECK_EQ(f.table.known(), 0u);
  CHECK_EQ(f.table.stats().no_memory, 1u);
  CHECK_EQ(f.table.stats().left_out, 1u);
  f.refuse = false;
  f.hear(message().printer("Laser", "printer.local", laser));
  CHECK_EQ(f.news.size(), 1u);
  CHECK_EQ(f.blocks, 4); // the service, its host, the address and the source
}

TEST_CASE("mdns-browse: the places go back when the table does") {
  int blocks = 0;
  bool refuse = false;
  {
    mdns::browse_table<counting_memory> t({.seed = {1, 2}, .type = "_ipp._tcp"}, instant{},
                                          counting_memory{&blocks, &refuse});
    for (std::uint32_t i = 0; i < 5; ++i)
      t.heard(message().ptr(instance(std::to_string(i))).bytes(), source(i), instant{});
    CHECK_EQ(blocks, 10); // each with its source
  }
  CHECK_EQ(blocks, 0);
}

TEST_CASE("mdns-browse: a name keeps its letters, and loses what would steer a display") {
  const auto shown = [](std::string_view label) {
    follower f;
    f.hear(message().printer(label, "printer.local", laser));
    REQUIRE(f.news.size() == 1);
    CHECK_EQ(std::string(f.news[0].label()), std::string(label));
    return std::string(f.news[0].name);
  };
  using namespace std::string_view_literals;
  CHECK_EQ(shown("K\xc3\xbc"
                 "che"),
           "K\xc3\xbc"
           "che");
  CHECK_EQ(shown("\xe5\x8d\xb0\xe5\x88\xb7 \xf0\x9f\x96\xa8"), // three bytes, and four
           "\xe5\x8d\xb0\xe5\x88\xb7 \xf0\x9f\x96\xa8");
  CHECK_EQ(shown("\x1b[2J\n\x7f\0x"sv), "?[2J???x");
  CHECK_EQ(shown("a\xc2\x80z\xc2\x9fz\xc2\xa0z"), "a?z?z\xc2\xa0z"); // U+0080 to U+009F
  // U+2027 to U+202F, then U+205F to U+2070.
  CHECK_EQ(shown("\xe2\x80\xa7\xe2\x80\xa8\xe2\x80\xa9\xe2\x80\xaa\xe2\x80\xae\xe2\x80\xaf"),
           "\xe2\x80\xa7????\xe2\x80\xaf");
  CHECK_EQ(shown("\xe2\x81\x9f\xe2\x81\xa0\xe2\x81\xa6\xe2\x81\xaf\xe2\x81\xb0"),
           "\xe2\x81\x9f???\xe2\x81\xb0");
  // U+200A to U+2010: the joiners between them are letters' own.
  CHECK_EQ(shown("\xe2\x80\x8a\xe2\x80\x8b\xe2\x80\x8c\xe2\x80\x8d\xe2\x80\x8e\xe2\x80\x8f\xe2"
                 "\x80\x90"),
           "\xe2\x80\x8a?\xe2\x80\x8c\xe2\x80\x8d??\xe2\x80\x90");
  // One each, with its neighbor: U+00AD, U+061C, U+180E, U+FEFF, U+FFF9 and U+FFFB, U+E0061.
  CHECK_EQ(shown("\xc2\xad\xc2\xae"), "?\xc2\xae");
  CHECK_EQ(shown("\xd8\x9b\xd8\x9c\xd8\x9d"), "\xd8\x9b?\xd8\x9d");
  CHECK_EQ(shown("\xe1\xa0\x8d\xe1\xa0\x8e\xe1\xa0\x90"), "\xe1\xa0\x8d?\xe1\xa0\x90");
  CHECK_EQ(shown("\xef\xbb\xbe\xef\xbb\xbf\xef\xbc\x80"), "\xef\xbb\xbe?\xef\xbc\x80");
  CHECK_EQ(shown("\xef\xbf\xb8\xef\xbf\xb9\xef\xbf\xbb\xef\xbf\xbc"), "\xef\xbf\xb8??\xef\xbf\xbc");
  CHECK_EQ(shown("\xf3\x9f\xbf\xbf\xf3\xa0\x80\x80\xf3\xa0\xbf\xbf\xf3\xa1\x80\x80"),
           "\xf3\x9f\xbf\xbf??\xf3\xa1\x80\x80");
  // Cut short, a lone second byte, too long a form, a surrogate, over U+10FFFF.
  CHECK_EQ(shown("a\xc3"), "a?");
  CHECK_EQ(shown("a\xe5\x8d"), "a??");
  CHECK_EQ(shown("\xc3(\xbc"), "?(?");
  CHECK_EQ(shown("\xc0\x9b|\xe0\x9f\xbf|\xf0\x8f\xbf\xbf"), "??|???|????");
  CHECK_EQ(shown("\xed\x9f\xbf|\xed\xa0\x80|\xee\x80\x80"), "\xed\x9f\xbf|???|\xee\x80\x80");
  CHECK_EQ(shown("\xf4\x8f\xbf\xbf|\xf4\x90\x80\x80|\xf5\x80"), "\xf4\x8f\xbf\xbf|????|??");
  CHECK_EQ(shown(std::string(63, '\x01')), std::string(63, '?'));
}

TEST_CASE("mdns-browse: a message cut anywhere is read as far as it goes, and not past it") {
  message whole;
  whole.printer("Laser", "printer.local", laser);
  const auto all = whole.bytes();
  message query(0);
  query.question(type_name, dns::type_ptr).ptr(instance("Laser"));
  const auto asked_too = query.bytes();
  for (const auto from : {all, asked_too})
    for (std::size_t n = 0; n < from.size(); ++n) {
      follower f;
      auto copy = std::make_unique<std::byte[]>(n);
      std::memcpy(copy.get(), from.data(), n);
      f.table.heard({copy.get(), n}, source(1), f.now);
      f.work();
      CHECK_EQ(f.news.size(), 0u);
      CHECK_EQ(f.table.stats().malformed, 1u);
    }
}

TEST_CASE("mdns-browse: a message with an error or another operation is passed over") {
  for (const std::uint16_t flags : {std::uint16_t{0x8403}, std::uint16_t{0xa400}}) {
    follower f;
    f.hear(message(flags).printer("Laser", "printer.local", laser));
    CHECK_EQ(f.table.known(), 0u);
  }
}

TEST_CASE("mdns-browse: a program that draws the list anew gets each complete service") {
  follower f;
  f.hear(message().printer("Laser", "printer.local", laser));
  f.hear(message().printer("Fax", "fax.local", other));
  f.hear(message().ptr(instance("Half")));
  std::string names;
  f.table.each(f.now, [&](const mdns::service_news& s) { names += std::string(s.name) + ";"; });
  CHECK_EQ(names, "Laser;Fax;");
}

TEST_CASE("mdns-browse: every change and every mistake in a text has words") {
  CHECK_EQ(std::string(describe(service_change::came)), "came");
  CHECK_EQ(std::string(describe(service_change::moved)), "moved");
  CHECK_EQ(std::string(describe(service_change::gone)), "gone");
  std::vector<std::string> texts;
  for (int i = 0; i <= static_cast<int>(mdns::text_error::too_long); ++i)
    texts.emplace_back(describe(static_cast<mdns::text_error>(i)));
  CHECK_EQ(texts.size(), 6u);
  std::sort(texts.begin(), texts.end());
  CHECK(std::adjacent_find(texts.begin(), texts.end()) == texts.end());
}
