// mdns::browse_table (vtr/mdns/browse.hpp) when something runs out: a place that becomes free, a
// service that the driver keeps, memory that is refused, and what many addresses cost.
#include "browse_follower.hpp"

#include <chrono>
#include <string>
#include <vtr/mdns/detail/browse_records.hpp>

using namespace vtr;
using namespace vtr::time;
using namespace browse_test;

namespace {

const dns::name laser_name = instance("Laser");

// `f` hears this without memory for anything new.
void hear_without_memory(follower& f, message m) {
  f.refuse = true;
  f.hear(m);
  f.refuse = false;
}

} // namespace

TEST_CASE("mdns-browse: a source with half of the places takes none of what others have begun") {
  for (const bool half : {false, true}) {
    follower f(4);
    f.hear(message().printer("A", "cups.local", laser), 1);
    if (half)
      f.hear(message().printer("B", "cups.local", laser), 1);
    else
      f.hear(message().printer("B", "fax.local", other), 4);
    f.hear(message().ptr(instance("Half")), 2);
    f.hear(message().ptr(instance("Other half")), 3);
    f.hear(message().printer("C", "cups.local", laser), 1);
    CHECK_EQ(f.table.stats().pushed_out, half ? 0u : 1u);
    CHECK_EQ(f.table.stats().left_out, half ? 1u : 0u);
    CHECK_EQ(f.news.size(), half ? 2u : 3u);
  }
}

TEST_CASE(
    "mdns-browse: whoever found no place is asked for within a second of the end of another") {
  follower f(1);
  f.hear(message().printer("Laser", "printer.local", laser), 1);
  f.hear(message().printer("Fax", "fax.local", other), 2);
  CHECK_EQ(f.table.stats().left_out, 1u);
  f.run(seconds(1200)); // the next question for the type is minutes away
  const instant goes = f.now;
  f.hear(message().ptr(laser_name, 0), 1);
  f.run(milliseconds(1200));
  const auto asked = f.times(type_name, dns::type_ptr, goes);
  REQUIRE(asked.size() == 1);
  CHECK(asked[0] >= 1020);
  CHECK(asked[0] <= 1120);
  f.hear(message().printer("Fax", "fax.local", other), 2);
  CHECK_EQ(std::string(f.news.back().name), "Fax");
  // Nobody is left out now: the end of this one is no reason to ask.
  f.run(seconds(1200));
  const instant again = f.now;
  f.hear(message().ptr(instance("Fax"), 0), 2);
  f.run(milliseconds(1900));
  CHECK_EQ(f.times(type_name, dns::type_ptr, again).size(), 0u);
}

TEST_CASE("mdns-browse: one that was pushed out is asked for like one that found no place") {
  follower f(1);
  f.hear(message().ptr(laser_name), 1); // incomplete: it makes room for the other
  f.hear(message().printer("Fax", "fax.local", other), 2);
  CHECK_EQ(f.table.stats().pushed_out, 1u);
  f.run(seconds(1200));
  const instant goes = f.now;
  f.hear(message().ptr(instance("Fax"), 0), 2);
  f.run(milliseconds(1200));
  CHECK_EQ(f.times(type_name, dns::type_ptr, goes).size(), 1u);
}

TEST_CASE(
    "mdns-browse: a service that the driver keeps takes no place, and makes room for nobody") {
  follower f(1);
  const auto label = [](const char* text) {
    return std::span(reinterpret_cast<const std::uint8_t*>(text), std::strlen(text));
  };
  f.hear(message().printer("Laser", "printer.local", laser), 1);
  f.table.keep(label("LASER"), true, f.now); // case is no difference in a name
  f.hear(message().printer("Fax", "fax.local", other), 2);
  CHECK_EQ(f.news.size(), 2u); // both are there
  // A name that the driver keeps has a place when the table is full.
  auto third = message().printer("Hall", "hall.local", other);
  f.table.heard(third.bytes(), source(3), f.now,
                [](std::span<const std::uint8_t> name) { return name.size() == 4; });
  f.work();
  CHECK_EQ(f.news.size(), 3u);
  f.hear(message().printer("Attic", "attic.local", other), 4);
  CHECK_EQ(f.news.size(), 3u);
  CHECK_EQ(f.table.stats().left_out, 1u);
  // One that is kept no more ends where there is no place for it.
  f.table.keep(label("Hall"), false, f.now);
  f.work();
  REQUIRE(f.news.size() == 4);
  CHECK(f.news[3].what == mdns::service_change::gone);
  CHECK_EQ(std::string(f.news[3].name), "Hall");
  // Where there is one it stays.
  f.hear(message().ptr(instance("Fax"), 0), 2);
  f.run(milliseconds(1001));
  f.table.keep(label("Laser"), false, f.now);
  f.work();
  CHECK_EQ(f.news.size(), 5u); // the end of the fax alone
  CHECK_EQ(f.table.known(), 1u);
}

TEST_CASE("mdns-browse: a service that found no memory is asked for a second later, then more "
          "rarely") {
  follower f;
  f.run(seconds(1200));
  const instant said = f.now;
  hear_without_memory(f, message().printer("Laser", "printer.local", laser));
  f.run(milliseconds(1100));
  REQUIRE(f.times(type_name, dns::type_ptr, said).size() == 1);
  CHECK_EQ(f.times(type_name, dns::type_ptr, said)[0], 1000);
  hear_without_memory(f, message().printer("Laser", "printer.local", laser));
  f.run(milliseconds(1900));
  CHECK_EQ(f.times(type_name, dns::type_ptr, said).size(), 1u);
  f.run(milliseconds(200));
  CHECK_EQ(f.times(type_name, dns::type_ptr, said).size(), 2u);
  f.hear(message().printer("Laser", "printer.local", laser));
  CHECK_EQ(f.news.size(), 1u);
  // After one that found memory it is a second again.
  const instant later = f.now;
  hear_without_memory(f, message().printer("Fax", "fax.local", other));
  f.run(milliseconds(1100));
  CHECK_EQ(f.times(type_name, dns::type_ptr, later).size(), 1u);
}

TEST_CASE("mdns-browse: another host, address or text that finds no memory is asked for again") {
  follower f({.seed = {1, 2}, .type = "_ipp._tcp", .ipv6 = true, .texts = true});
  f.hear(message().printer("Laser", "printer.local", laser).txt(laser_name, "\x01x"));
  REQUIRE(f.news.size() == 1);
  f.run(seconds(30));
  instant said = f.now;
  hear_without_memory(f, message().srv(laser_name, "elsewhere.local", 631));
  f.run(milliseconds(1200)); // the old one is wrong, and has a second left
  CHECK_EQ(f.times(laser_name, dns::type_srv, said).size(), 1u);
  f.hear(message().srv(laser_name, "elsewhere.local", 631).a("elsewhere.local", other));
  CHECK(f.news.back().address == other);

  f.run(seconds(30));
  said = f.now;
  hear_without_memory(f, message().txt(laser_name, "\x01y"));
  f.run(milliseconds(1200));
  CHECK_EQ(f.times(laser_name, dns::type_txt, said).size(), 1u);
  f.hear(message().txt(laser_name, "\x01y"));

  // One address of several: the service is there meanwhile.
  f.run(seconds(20));
  const dns::name host = named("elsewhere.local");
  const auto wide = io::ipv6_address::from_groups(0x2001, 0xdb8, 0, 0, 0, 0, 0, 0x11);
  said = f.now;
  hear_without_memory(f, message().aaaa("elsewhere.local", wide));
  f.run(milliseconds(200));
  CHECK_EQ(f.times(host, dns::type_aaaa, said).size(), 1u);
  f.hear(message().a("elsewhere.local", other).aaaa("elsewhere.local", wide));
  CHECK(f.news.back().address6 == wide);
  said = f.now;
  f.run(seconds(20));
  CHECK_EQ(f.times(host, dns::type_aaaa, said).size(), 0u);
}

TEST_CASE("mdns-browse: a host is asked for after a sleep, also when it had moved just before") {
  follower f;
  f.hear(message().printer("Laser", "printer.local", laser));
  f.run(seconds(60));
  f.hear(message().a("printer.local", other)); // the old address has a second left
  f.run(milliseconds(500));
  const instant slept = f.now;
  f.table.doubt(f.now, seconds(10));
  f.run(milliseconds(1200));
  CHECK_EQ(f.times(named("printer.local"), dns::type_a, slept).size(), 1u);
  f.hear(message().srv(laser_name, "printer.local", 631).a("printer.local", other).ptr(laser_name));
  f.run(seconds(20));
  CHECK_EQ(f.news.size(), 2u); // it never went
}

TEST_CASE("mdns-browse: a name belongs to who announces it once the one before fell silent") {
  follower f(4);
  // Two names of one sender, which then falls silent; two others take them.
  for (const char* label : {"A", "B"})
    f.hear(message().printer(label, "old.local", laser), 1);
  f.run(seconds(130));
  f.hear(message().printer("A", "a.local", laser), 2);
  f.hear(message().printer("B", "b.local", laser), 3);
  for (const char* label : {"C", "D"})
    f.hear(message().printer(label, "c.local", laser), 4);
  // Nobody has more than half: a fifth finds no place, and nobody goes for it.
  const auto told = f.news.size();
  f.hear(message().printer("E", "e.local", other), 5);
  CHECK_EQ(f.news.size(), told);
  CHECK_EQ(f.table.stats().left_out, 1u);
  // While the one who has it is there, saying so takes nobody's name over.
  follower g(4);
  for (const char* label : {"A", "B"})
    g.hear(message().printer(label, "a.local", laser), 1);
  for (const char* label : {"C", "D"})
    g.hear(message().printer(label, "c.local", laser), 2);
  for (const char* label : {"A", "B"})
    g.hear(message().ptr(instance(label)), 2);
  g.hear(message().printer("E", "e.local", other), 5);
  CHECK_EQ(g.news.size(), 4u);
}

TEST_CASE("mdns-browse: whoever takes the names of one that fell silent holds their places") {
  follower f(4);
  for (const char* label : {"A", "B", "C"})
    f.hear(message().printer(label, "same.local", laser), 1);
  f.run(seconds(130)); // the host has ended, and the names are known still
  for (const char* label : {"A", "B", "C"})
    f.hear(message().printer(label, "same.local", laser), 2);
  f.hear(message().printer("D", "d.local", laser), 3);
  CHECK_EQ(f.table.stats().pushed_out, 0u);
  // The second has three of four places: the newest of them is for who comes.
  f.hear(message().printer("E", "e.local", other), 4);
  CHECK_EQ(f.table.stats().pushed_out, 1u);
  CHECK_EQ(f.table.stats().left_out, 0u);
  CHECK_EQ(std::string(f.news.back().name), "E");
}

TEST_CASE("mdns-browse: a sender that has half of the places pushes nobody out") {
  follower f(4);
  f.hear(message().ptr(instance("A")), 1); // incomplete: a place that others may have
  f.hear(message().printer("B", "b.local", laser), 2);
  for (const char* label : {"C", "D"})
    f.hear(message().printer(label, "c.local", laser), 3);
  f.hear(message().printer("E", "c.local", laser), 3);
  CHECK_EQ(f.table.stats().pushed_out, 0u);
  CHECK_EQ(f.table.stats().left_out, 1u);
  f.hear(message().printer("F", "f.local", other), 4);
  CHECK_EQ(f.table.stats().pushed_out, 1u);
}

TEST_CASE("mdns-browse: one that the driver keeps makes room for nobody, incomplete or not") {
  follower f(1);
  f.table.heard(message().ptr(laser_name).bytes(), source(1), f.now,
                [](std::span<const std::uint8_t>) { return true; });
  f.hear(message().printer("Fax", "fax.local", other), 2);
  f.hear(message().printer("Hall", "hall.local", other), 3);
  CHECK_EQ(f.table.stats().pushed_out, 0u);
  CHECK_EQ(f.table.stats().left_out, 1u);
  CHECK_EQ(f.table.known(), 2u);
}

TEST_CASE(
    "mdns-browse: a question for who found no memory does not put off the next ordinary one") {
  follower f;
  f.run(seconds(1200)); // the ordinary ones were 1, 2, 4, ... 512 s apart, the last at 1023 s
  const instant said = f.now;
  hear_without_memory(f, message().printer("Laser", "printer.local", laser));
  f.run(seconds(1000));
  const auto asked = f.times(type_name, dns::type_ptr, said);
  REQUIRE(asked.size() == 2);
  CHECK_EQ(asked[0], 1000);
  CHECK(asked[1] > 840'000); // 1024 s after that one
  CHECK(asked[1] < 850'000);
}

TEST_CASE("mdns-browse: a host's 16,000 addresses cost each message a step for each, not for each "
          "of its records") {
  follower f({.seed = {1, 2}, .type = "_ipp._tcp", .ipv6 = true});
  f.hear(message().ptr(laser_name).srv(laser_name, "printer.local", 631));
  const auto began = std::chrono::steady_clock::now();
  std::uint16_t last = 0;
  for (int i = 0; i < 160; ++i) {
    message m;
    for (int k = 0; k < 100; ++k)
      m.aaaa("printer.local", io::ipv6_address::from_groups(0x2001, 0xdb8, 0, 0, 0, 0, 1, ++last),
             86400, shared);
    const auto view = m.bytes();
    f.table.heard(view, source(1), f.now);
  }
  const auto took = std::chrono::steady_clock::now() - began;
  // Some 15 ms with optimization; a step for each record and address would be over a second.
  CHECK(took < std::chrono::milliseconds(600));
  std::size_t count = 0;
  f.table.each_note([&](const mdns::no_note& note) {
    if (const auto s = f.table.view(note, f.now))
      s->each_address([&](const io::ipv6_address&, bool) { ++count; });
  });
  CHECK_EQ(count, 16000u);
}

TEST_CASE("mdns-browse: names are one in every case of their letters, and no others are") {
  const random::key key{1, 2};
  const auto lower = [](int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; };
  bool compared = true, hashed = true;
  // Every byte against every other, at the first and the last place in a word, and past it.
  for (const std::size_t at : {std::size_t{0}, std::size_t{7}, std::size_t{8}})
    for (int a = 0; a < 256; ++a)
      for (int b = 0; b < 256; ++b) {
        std::array<std::uint8_t, 9> one{'L', 'a', 0xff, 'e', 'R', 0x80, 'x', '-', '2'}, two = one;
        one[at] = static_cast<std::uint8_t>(a);
        two[at] = static_cast<std::uint8_t>(b);
        const bool same = lower(a) == lower(b);
        compared = compared && mdns::same_name(one, two) == same;
        hashed = hashed && (mdns::name_hash(key, one) == mdns::name_hash(key, two)) == same;
      }
  CHECK(compared);
  CHECK(hashed);
  const std::array<std::uint8_t, 255> longest{};
  for (std::size_t size = 0; size < longest.size(); ++size) {
    CHECK(!mdns::same_name(std::span(longest).first(size), longest));
    CHECK(mdns::name_hash(key, std::span(longest).first(size)) != mdns::name_hash(key, longest));
  }
}

TEST_CASE("mdns-browse: senders whose addresses differ in one bit have different hashes") {
  const random::key key{1, 2};
  io::ipv6_address a = io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 0x41), b = a;
  b.bytes[15] = 0x61; // the bit that tells "A" from "a"
  CHECK(mdns::detail::hash_of(key, a) != mdns::detail::hash_of(key, b));
  CHECK(mdns::detail::hash_of(key, a) == mdns::detail::hash_of(key, a));
}
