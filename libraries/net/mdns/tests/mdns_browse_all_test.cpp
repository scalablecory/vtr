// mdns::browse_table (vtr/mdns/browse.hpp) with IPv6 addresses and the texts of services, for a
// host that was away (RFC 6762 10.4), and as a driver of several tables uses it.
#include "browse_follower.hpp"

#include <string>

using namespace vtr;
using namespace vtr::time;
using namespace browse_test;
using mdns::service_change;

namespace {

constexpr auto wide = io::ipv6_address::from_groups(0x2001, 0xdb8, 0, 0, 0, 0, 0, 0x11);
constexpr auto wide2 = io::ipv6_address::from_groups(0x2001, 0xdb8, 0, 0, 0, 0, 0, 0x12);
constexpr auto near_by = io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 0x11);
constexpr auto near_by2 = io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 0x12);

struct wants {
  bool ipv6 = false, texts = false;
};
mdns::browse_config with(wants w) {
  return {.seed = {1, 2}, .type = "_ipp._tcp", .ipv6 = w.ipv6, .texts = w.texts};
}
constexpr const char* host = "printer.local";
const dns::name service = instance("Laser");

// The pointer and the place, without an address.
message half() {
  message m;
  m.ptr(service).srv(service, host, 631);
  return m;
}
std::string text_of(follower& f) {
  std::string out = "(no service)";
  f.table.each_note([&](const mdns::no_note& note) {
    if (const auto s = f.table.view(note, f.now))
      out = std::string(s->text);
  });
  return out;
}

} // namespace

TEST_CASE("mdns-browse6: a service on a host with IPv6 alone is found when that is asked for") {
  for (const bool local : {false, true}) {
    follower f(with({.ipv6 = true}));
    f.hear(half().aaaa(host, local ? near_by : wide));
    REQUIRE(f.news.size() == 1);
    CHECK(f.news[0].address.is_any());
    CHECK(f.news[0].address6 == (local ? io::ipv6_address{} : wide));
    CHECK(f.news[0].link_local == (local ? near_by : io::ipv6_address{}));
    f.run(seconds(121));
    CHECK(f.news.back().what == service_change::gone);
    CHECK_EQ((f.news_at.back() - f.news_at.front()).count_ms(), 120000);
  }
  follower without;
  without.hear(half().aaaa(host, wide));
  without.run(seconds(10));
  CHECK_EQ(without.news.size(), 0u);
  CHECK_EQ(without.times(named(host), dns::type_aaaa, instant{}).size(), 0u);
}

TEST_CASE("mdns-browse6: a host's missing addresses are asked for together, of both kinds") {
  follower f(with({.ipv6 = true}));
  f.hear(half());
  const instant heard = f.now;
  f.run(milliseconds(500));
  const auto four = f.times(named(host), dns::type_a, heard);
  CHECK(four == f.times(named(host), dns::type_aaaa, heard));
  REQUIRE(four.size() == 1);
  CHECK(four[0] >= 20 && four[0] <= 120);
  // One kind is enough to reach it: the other is not asked for.
  f.hear(message().a(host, laser));
  const instant whole = f.now;
  f.run(seconds(60));
  CHECK_EQ(f.news.size(), 1u);
  CHECK_EQ(f.times(named(host), dns::type_aaaa, whole).size(), 0u);
}

TEST_CASE("mdns-browse6: each address of a host lives, is asked for again and is replaced on "
          "its own") {
  follower f(with({.ipv6 = true}));
  f.hear(half()
             .srv(service, host, 631, 4500)
             .a(host, laser, 4500)
             .aaaa(host, wide)
             .aaaa(host, near_by));
  REQUIRE(f.news.size() == 1);
  CHECK(f.news[0].address == laser);
  CHECK(f.news[0].address6 == wide);
  CHECK(f.news[0].link_local == near_by);
  const instant heard = f.now;
  f.run(seconds(100));
  const auto again = f.times(named(host), dns::type_aaaa, heard);
  REQUIRE(again.size() >= 1);
  CHECK(again[0] >= 96000 && again[0] <= 98400); // 80 to 82 % of 120 s
  CHECK_EQ(f.times(named(host), dns::type_a, heard).size(), 0u);
  // Another one in the place of the first, with the cache-flush bit.
  f.hear(message().aaaa(host, wide2).aaaa(host, near_by));
  REQUIRE(f.news.size() == 2);
  CHECK(f.news[1].what == service_change::moved);
  CHECK(f.news[1].address6 == wide2);
  CHECK(f.news[1].link_local == near_by);
  f.run(seconds(5));
  f.hear(message().aaaa(host, near_by2));
  REQUIRE(f.news.size() == 3);
  CHECK(f.news[2].address6 == wide2);
  CHECK(f.news[2].link_local == near_by2);
  // It says goodbye to one of them: the program hears that the address is not there any more.
  f.hear(message().aaaa(host, wide2, 0));
  f.run(seconds(2));
  REQUIRE(f.news.size() == 4);
  CHECK(f.news[3].what == service_change::moved);
  CHECK(f.news[3].address6.is_any());
  CHECK(f.news[3].link_local == near_by2);
}

TEST_CASE("mdns-browse6: a second service of a known host has all its addresses") {
  follower f(with({.ipv6 = true}));
  f.hear(half().aaaa(host, wide).aaaa(host, near_by));
  f.hear(message().ptr(instance("Fax")).srv(instance("Fax"), host, 515));
  REQUIRE(f.news.size() == 2);
  CHECK(f.news[1].address6 == wide);
  CHECK(f.news[1].link_local == near_by);
}

TEST_CASE("mdns-browse6: an address that no host has, or of another length, is passed over") {
  follower f(with({.ipv6 = true}));
  f.hear(half());
  for (const auto& bad : {io::ipv6_address::any(), io::ipv6_address::loopback(),
                          io::ipv6_address::all_nodes(), io::ipv6_address::mapped(laser)})
    f.hear(message().aaaa(host, bad));
  std::byte longer[17]{};
  std::memcpy(longer, wide.bytes.data(), 16);
  f.hear(message().record(named(host), dns::type_aaaa, unique, 120, longer));
  f.hear(message().record(named(host), dns::type_aaaa, unique, 120, std::span(longer, 15)));
  CHECK_EQ(f.news.size(), 0u);
}

TEST_CASE("mdns-browse-text: a service is told of with what it says about itself") {
  follower f(with({.texts = true}));
  f.hear(half().a(host, laser));
  CHECK_EQ(f.news.size(), 0u); // its text may still come
  f.hear(message().txt(service, "\x08ty=Laser"));
  REQUIRE(f.news.size() == 1);
  CHECK_EQ(text_of(f), "\x08ty=Laser");
  CHECK_EQ(f.blocks, 5); // the service, its text, its host, the address and the source
  const instant whole = f.now;
  f.run(seconds(60));
  CHECK_EQ(f.times(service, dns::type_txt, whole).size(), 0u);
  // The same again is no news; another is, without the bit only once the first has ended.
  f.hear(message().txt(service, "\x08ty=Laser"));
  f.hear(message().txt(service, "\x05ty=No", 4500, shared));
  CHECK_EQ(f.news.size(), 1u);
  f.hear(message().txt(service, "\x05ty=No"), 12);
  CHECK_EQ(f.news.size(), 1u); // another neighbor, in the same second: of the same set
  follower same(with({.texts = true}));
  same.hear(message().printer("Laser", host, laser).txt(service, "\x08ty=Laser"));
  same.hear(message().txt(service, "\x05ty=No"));
  CHECK_EQ(same.news.size(), 2u); // the neighbor itself
  f.run(seconds(2));
  f.hear(message().txt(service, "\x05ty=No"));
  REQUIRE(f.news.size() == 2);
  CHECK(f.news[1].what == service_change::moved);
  CHECK_EQ(text_of(f), "\x05ty=No");
  CHECK_EQ(f.blocks, 5);
}

TEST_CASE("mdns-browse-text: one that never says a text is told of without, after it was asked "
          "for twice (RFC 6763 6.1)") {
  follower f(with({.texts = true}));
  f.hear(half().a(host, laser));
  const instant heard = f.now;
  f.run(seconds(3));
  const auto asked = f.times(service, dns::type_txt, heard);
  REQUIRE(asked.size() >= 2);
  CHECK(asked[0] >= 20 && asked[0] <= 120);
  REQUIRE(f.news.size() == 1);
  CHECK_EQ((f.news_at[0] - heard).count_ms(), asked[1] + 250);
  CHECK_EQ(text_of(f), "");
  // It says one later after all.
  f.hear(message().txt(service, "\x01x"));
  REQUIRE(f.news.size() == 2);
  CHECK(f.news[1].what == service_change::moved);
}

TEST_CASE("mdns-browse-text: a text is asked for again as its life ends, and its end is not the "
          "service's") {
  follower f(with({.texts = true}));
  f.hear(message()
             .ptr(service)
             .srv(service, host, 631, 4500)
             .a(host, laser, 4500)
             .txt(service, "\x01x", 120));
  const instant heard = f.now;
  f.run(seconds(200));
  const auto asked = f.times(service, dns::type_txt, heard);
  REQUIRE(asked.size() >= 5);
  CHECK(asked[0] >= 96000 && asked[0] <= 98400);
  CHECK(asked[4] >= 120000);
  CHECK_EQ(f.news.size(), 1u);
  CHECK_EQ(text_of(f), "\x01x");
}

TEST_CASE("mdns-browse-text: a text of a service that is not known, or of an empty one, takes no "
          "memory") {
  follower f(with({.texts = true}));
  f.hear(message().txt(service, "\x01x"));
  CHECK_EQ(f.blocks, 0);
  f.hear(half().a(host, laser).txt(service, ""));
  CHECK_EQ(f.news.size(), 1u);
  CHECK_EQ(f.blocks, 4); // the service, its host, the address and the source
  follower without;
  without.hear(message().printer("Laser", host, laser).txt(service, "\x01x"));
  CHECK_EQ(without.blocks, 4);
}

TEST_CASE("mdns-browse-text: a text that finds no memory is asked for again") {
  follower f(with({.texts = true}));
  f.hear(half().a(host, laser));
  f.refuse = true;
  f.hear(message().txt(service, "\x01x"));
  CHECK_EQ(f.table.stats().no_memory, 1u);
  CHECK_EQ(f.news.size(), 0u);
  f.refuse = false;
  const instant then = f.now;
  f.run(milliseconds(200));
  CHECK_EQ(f.times(service, dns::type_txt, then).size(), 1u);
  f.hear(message().txt(service, "\x01x"));
  CHECK_EQ(f.news.size(), 1u);
}

TEST_CASE("mdns-browse: a placeholder of a printer without LPR, port 0, is no service "
          "(RFC 6763 8)") {
  follower f;
  f.hear(message().printer("Laser", host, laser, 0));
  CHECK_EQ(f.news.size(), 0u);
  f.hear(message().printer("Laser", host, laser, 515));
  CHECK_EQ(f.news.size(), 1u);
}

TEST_CASE("mdns-browse: when nothing is said, the table grows while there is memory") {
  follower f(mdns::browse_config{.seed = {1, 2}, .type = "_ipp._tcp"});
  for (int i = 0; i < 3000; ++i) {
    const std::string name = "Laser " + std::to_string(i);
    auto one = message().printer(name, host, laser);
    f.table.heard(one.bytes(), source(1), f.now);
  }
  CHECK_EQ(f.table.known(), 3000u);
  CHECK_EQ(f.table.stats().left_out, 0u);
}

TEST_CASE("mdns-browse: after a time away what is known is asked for anew, and ends soon if "
          "nobody answers (RFC 6762 10.4)") {
  for (const bool answers : {true, false}) {
    follower f(with({.ipv6 = true, .texts = true}));
    f.hear(half().a(host, laser).aaaa(host, wide).txt(service, "\x01x"));
    f.run(seconds(30));
    const instant back = f.now;
    f.questions.clear();
    f.table.doubt(f.now, seconds(10));
    f.table.ask_anew(f.now);
    f.run(milliseconds(200));
    // The printer is not told that it is known: else it would keep silent.
    REQUIRE(f.questions.size() == 1);
    CHECK_EQ(f.questions[0].message.count(type_name, dns::type_ptr), 1);
    CHECK_EQ(f.questions[0].message.known.size(), 0u);
    if (answers) {
      f.hear(half().a(host, laser).txt(service, "\x01x"));
      f.run(seconds(20));
      // What did not come with the answer was asked for once; its end alone is told.
      const auto asked = f.times(named(host), dns::type_aaaa, back);
      REQUIRE(asked.size() == 1);
      CHECK(asked[0] >= 1020 && asked[0] <= 1120);
      CHECK_EQ(f.times(named(host), dns::type_a, back).size(), 0u);
      REQUIRE(f.news.size() == 2);
      CHECK(f.news[1].what == service_change::moved);
      CHECK(f.news[1].address6.is_any());
      continue;
    }
    f.run(seconds(20));
    REQUIRE(f.news.size() == 2);
    CHECK(f.news[1].what == service_change::gone);
    CHECK_EQ((f.news_at[1] - back).count_ms(), 10000);
  }
}

TEST_CASE("mdns-browse: a doubted service is no known answer, however short its time was") {
  for (const bool doubted : {false, true}) {
    follower f;
    f.run(seconds(100)); // the next question for the type is seconds away
    // Ten seconds, for which it is believed on, are more than half of this time (RFC 6762 7.1).
    f.hear(message().ptr(service, 15).srv(service, host, 631).a(host, laser));
    f.questions.clear();
    if (doubted)
      f.table.doubt(f.now, seconds(10));
    f.table.ask_anew(f.now);
    f.run(milliseconds(200));
    REQUIRE(f.questions.size() == 1);
    CHECK_EQ(f.questions[0].message.known.size(), doubted ? 0u : 1u);
  }
}

TEST_CASE("mdns-browse: after a time away whoever answers with a pointer alone is asked for the "
          "rest once") {
  follower f(with({.texts = true}));
  f.hear(half().a(host, laser).txt(service, "\x01x"));
  f.run(seconds(30));
  const instant back = f.now;
  f.table.doubt(f.now, seconds(10));
  f.table.ask_anew(f.now);
  f.run(milliseconds(200));
  f.hear(message().ptr(service));
  f.run(seconds(5));
  for (const auto& [name, type] :
       {std::pair{service, dns::type_srv}, {service, dns::type_txt}, {named(host), dns::type_a}}) {
    const auto asked = f.times(name, type, back);
    REQUIRE(asked.size() == 1);
    CHECK(asked[0] >= 1020 && asked[0] <= 1120);
  }
}

TEST_CASE("mdns-browse: a service ends with its place, though its name and its host live on") {
  follower f;
  f.hear(message().ptr(service).srv(service, host, 631, 40).a(host, laser));
  f.run(seconds(60));
  REQUIRE(f.news.size() == 2);
  CHECK(f.news[1].what == service_change::gone);
  CHECK_EQ((f.news_at[1] - f.news_at[0]).count_ms(), 40000);
}

TEST_CASE("mdns-browse: a doubt does not lengthen a life") {
  follower f;
  f.hear(message().ptr(service).srv(service, host, 631).a(host, laser, 5));
  f.table.doubt(f.now, seconds(10));
  f.run(seconds(8));
  REQUIRE(f.news.size() == 2);
  CHECK_EQ((f.news_at[1] - f.news_at[0]).count_ms(), 5000);
}

TEST_CASE("mdns-browse: a driver of several tables visits what changed, and keeps a note with it") {
  struct note {
    int visits = 0;
  };
  instant now = instant{} + seconds(1000);
  mdns::browse_table<alloc::default_pool, note> table({.seed = {1, 2}, .type = "_ipp._tcp"}, now);
  auto one = message().printer("Laser", host, laser);
  table.heard(one.bytes(), source(1), now);
  auto two = message().ptr(instance("Half"));
  table.heard(two.bytes(), source(1), now);
  int there = 0, away = 0;
  const auto visit = [&](note& n, bool is_there) {
    ++n.visits;
    ++(is_there ? there : away);
    const auto s = table.view(n, now);
    CHECK_EQ(s.has_value(), is_there);
    if (!s)
      return;
    CHECK_EQ(std::string(s->label.begin(), s->label.end()), "Laser");
    CHECK(equal(s->host, named(host)));
    CHECK_EQ(s->port, 631);
    CHECK_EQ(int{s->type}, 0);
    CHECK(s->from == source(1));
  };
  CHECK(table.take_change(now, visit));
  CHECK(!table.take_change(now, visit)); // "Half" is not there yet
  CHECK_EQ(there, 1);
  CHECK_EQ(away, 0);
  table.each_note([&](note& n) {
    if (n.visits == 1)
      table.look_again(n);
  });
  CHECK(table.take_change(now, visit));
  CHECK_EQ(there, 2);
  // Its end is visited too, with the same note; then it is forgotten.
  CHECK_EQ(table.known(), 2u);
  now = now + seconds(4501);
  int visits = 0;
  CHECK(table.take_change(now, [&](note& n, bool is_there) {
    CHECK(!is_there);
    visits = n.visits;
  }));
  CHECK_EQ(visits, 2);
  CHECK(!table.take_change(now, visit));
  CHECK_EQ(table.known(), 0u);
}
