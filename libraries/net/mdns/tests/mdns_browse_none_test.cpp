// mdns::browse_table (vtr/mdns/browse.hpp) and what its neighbors say that they do not have, in an
// NSEC record (RFC 6762 6.1): it is not asked for, and nobody waits for it.
#include "browse_follower.hpp"

#include <cstring>
#include <memory>
#include <optional>
#include <random>
#include <string>

using namespace vtr;
using namespace vtr::time;
using namespace browse_test;
using mdns::service_change;
using mdns::detail::types_there;

namespace {

struct wants {
  bool ipv6 = false, texts = false;
};
mdns::browse_config with(wants w) {
  return {.seed = {1, 2}, .type = "_ipp._tcp", .ipv6 = w.ipv6, .texts = w.texts};
}
constexpr const char* host = "printer.local";
const dns::name host_name = named(host);
const dns::name service = instance("Laser");
constexpr auto by_itself = io::ipv4_address::from_octets(169, 254, 3, 4);

// The pointer and the place, without an address.
message half() {
  message m;
  m.ptr(service).srv(service, host, 631);
  return m;
}
std::size_t how_often(const follower& f, const dns::name& name, std::uint16_t type, instant since) {
  return f.times(name, type, since).size();
}
std::string text_of(follower& f) {
  std::string out = "(no service)";
  f.table.each_note([&](const mdns::no_note& note) {
    if (const auto s = f.table.view(note, f.now))
      out = std::string(s->text);
  });
  return out;
}

// What RFC 4034 4.1.2 and RFC 6762 6.1 say, done slowly: whether `type` is there; nothing when the
// data is not of the form that everybody has to know. `data` has no compressed name.
std::optional<bool> says(std::span<const std::byte> data, std::uint16_t type) {
  std::size_t at = 0, name = 1;
  while (at < data.size() && data[at] != std::byte{0}) {
    const auto label = std::to_integer<std::size_t>(data[at]);
    if (label > 63)
      return std::nullopt;
    at += 1 + label;
    name += 1 + label;
  }
  if (at >= data.size() || name > 255)
    return std::nullopt;
  const auto block = data.subspan(at + 1);
  if (block.size() < 3 || block[0] != std::byte{0})
    return std::nullopt;
  const auto length = std::to_integer<std::size_t>(block[1]);
  if (length < 1 || length > 32 || block.size() != 2 + length)
    return std::nullopt;
  std::string bits;
  for (const std::byte b : block.subspan(2))
    for (int i = 7; i >= 0; --i)
      bits += (std::to_integer<int>(b) >> i & 1) != 0 ? '1' : '0';
  return type < bits.size() && bits[type] == '1';
}

} // namespace

TEST_CASE(
    "mdns-browse-none: a host that has no IPv6 address, as it says, is asked for the IPv4 one "
    "alone (RFC 6762 6.1)") {
  for (const bool says_so : {false, true}) {
    follower f(with({.ipv6 = true}));
    message m = half();
    if (says_so)
      m.has_only(host_name, {dns::type_a});
    f.hear(m);
    const instant heard = f.now;
    f.run(seconds(10));
    CHECK_EQ(how_often(f, host_name, dns::type_a, heard),
             4u); // the first at once, and after 1, 3, 7 s
    CHECK_EQ(how_often(f, host_name, dns::type_aaaa, heard), says_so ? 0u : 4u);
    CHECK_EQ(f.table.stats().malformed, 0u);
  }
}

TEST_CASE(
    "mdns-browse-none: one with an address of its link alone is not asked for the kind that it "
    "has not") {
  follower f(with({.ipv6 = true}));
  f.hear(half().a(host, by_itself).has_only(host_name, {dns::type_a}));
  const instant heard = f.now;
  f.run(seconds(60));
  CHECK_EQ(how_often(f, host_name, dns::type_a, heard), 2u);
  CHECK_EQ(how_often(f, host_name, dns::type_aaaa, heard), 0u);
}

TEST_CASE("mdns-browse-none: a host without any address is left alone for two minutes at the most, "
          "and is there as soon as it says one") {
  for (const std::uint32_t ttl : {60u, 120u, 86400u, 0x7fffffffu})
    for (const bool ipv6 : {false, true}) {
      follower f(with({.ipv6 = ipv6}));
      f.hear(half().srv(service, host, 631, 86400).has_only(host_name, {}, ttl));
      const instant heard = f.now;
      const std::int64_t rest = std::min(ttl, 120u) * 1000;
      f.run(milliseconds(rest - 1));
      CHECK_EQ(how_often(f, host_name, dns::type_a, heard), 0u);
      f.run(seconds(20));
      const auto times = f.times(host_name, dns::type_a, heard);
      REQUIRE(times.size() == 5); // at once, and after 1, 3, 7 and 15 s
      CHECK_EQ(times[0], rest);
      CHECK_EQ(how_often(f, host_name, dns::type_aaaa, heard), ipv6 ? 5u : 0u);
      f.hear(message().has_only(host_name, {}, ttl));
      f.run(seconds(1));
      f.hear(message().a(host, laser));
      CHECK_EQ(f.news.size(), 1u);
    }
}

TEST_CASE("mdns-browse-none: who says every two minutes that it has nothing is asked ever more "
          "rarely all the same (RFC 6762 5.2)") {
  follower f(with({}));
  f.hear(half().ptr(service, 86400).srv(service, host, 631, 86400));
  const instant heard = f.now;
  std::size_t seen = 0;
  for (int i = 0; i < 24 * 3600; ++i) {
    f.run(seconds(1));
    if (const std::size_t n = how_often(f, host_name, dns::type_a, heard); n != seen) {
      seen = n;
      f.hear(message().has_only(host_name, {}));
    }
  }
  const auto times = f.times(host_name, dns::type_a, heard);
  for (std::size_t i = 2; i < times.size(); ++i)
    CHECK_EQ(std::max(times[i] - times[i - 1] + 2, // the times are cut to a millisecond
                      std::min(2 * (times[i - 1] - times[i - 2]), std::int64_t{3600'000})),
             times[i] - times[i - 1] + 2);
  CHECK_EQ(times.size(), 28u); // six in the first hour, then one in each
}

TEST_CASE("mdns-browse-none: a service that says it has no text is told of at once") {
  for (const bool says_so : {false, true}) {
    follower f(with({.texts = true}));
    message m = half().a(host, laser);
    if (says_so)
      m.has_only(service, {dns::type_srv});
    f.hear(m);
    const instant heard = f.now;
    f.run(seconds(5));
    REQUIRE(f.news.size() == 1);
    const std::int64_t after = (f.news_at[0] - heard).count_ms();
    CHECK(says_so ? after == 0 : after > 1250); // two questions, and the time for an answer
    CHECK_EQ(how_often(f, service, dns::type_txt, heard), says_so ? 0u : 2u);
    CHECK_EQ(text_of(f), "");
    f.hear(message().txt(service, "\x01x")); // it has one now
    CHECK_EQ(f.news.size(), 2u);
    CHECK_EQ(text_of(f), "\x01x");
  }
}

TEST_CASE("mdns-browse-none: a text whose time ran out, and that is no more, is gone from the "
          "service") {
  follower f(with({.texts = true}));
  f.hear(half()
             .ptr(service, 86400)
             .srv(service, host, 631, 86400)
             .a(host, laser, 86400)
             .txt(service, "\x01x", 60));
  f.run(seconds(70));
  CHECK_EQ(text_of(f), "\x01x"); // the last that is known, and asked for
  const int blocks = f.blocks;
  const std::size_t news = f.news.size();
  f.hear(message().has_only(service, {dns::type_srv}));
  const instant heard = f.now;
  CHECK_EQ(text_of(f), "");
  CHECK_EQ(f.blocks, blocks - 1);
  REQUIRE(f.news.size() == news + 1);
  CHECK(f.news.back().what == service_change::moved);
  f.run(milliseconds(119'990));
  CHECK_EQ(how_often(f, service, dns::type_txt, heard), 0u);
}

TEST_CASE("mdns-browse-none: that a service has no text is believed for two minutes at the most, "
          "and then asked twice; nobody can take a text away for good") {
  enum class way : std::uint8_t { waits, lists_it, takes_it_back };
  for (const std::uint32_t ttl : {1u, 120u, 86400u})
    for (const way how : {way::waits, way::lists_it, way::takes_it_back}) {
      follower f(with({.texts = true}));
      f.hear(half()
                 .ptr(service, 86400)
                 .srv(service, host, 631, 86400)
                 .a(host, laser, 86400)
                 .txt(service, "\x01x", 86400));
      f.run(seconds(5));
      // From anybody: the text says goodbye, and then there is none.
      f.hear(message().txt(service, "\x01x", 0), 66);
      f.run(milliseconds(1010));
      f.hear(message().has_only(service, {dns::type_srv}, ttl), 66);
      CHECK_EQ(text_of(f), "");
      std::int64_t first = std::min(ttl, 120u) * 1000;
      const instant heard = f.now;
      if (how != way::waits) {
        f.run(milliseconds(500));
        f.hear(how == way::lists_it
                   ? message().has_only(service, {dns::type_srv, dns::type_txt}, 120)
                   : message().has_only(service, {}, 0));
        first = 500;
      }
      f.run(seconds(200));
      const auto times = f.times(service, dns::type_txt, heard);
      REQUIRE(times.size() == 2); // who does not answer the second has none
      CHECK(times[0] >= first && times[0] <= first + 120);
      CHECK(times[1] >= times[0] + 999 && times[1] <= times[0] + 1200);
      f.hear(message().txt(service, "\x01x"));
      CHECK_EQ(text_of(f), "\x01x");
    }
}

TEST_CASE("mdns-browse-none: a text that says nothing, in either form, and none at all are the "
          "same to who follows the service") {
  using namespace std::string_view_literals;
  for (const auto nothing : {""sv, "\0"sv}) {
    follower f(with({.texts = true}));
    f.hear(half()
               .ptr(service, 86400)
               .srv(service, host, 631, 86400)
               .a(host, laser, 86400)
               .txt(service, nothing, 60));
    CHECK_EQ(f.news.size(), 1u);
    f.run(seconds(70)); // its time is over
    f.hear(message().has_only(service, {dns::type_srv}));
    f.hear(message().txt(service, "\0"sv, 60));
    f.hear(message().txt(service, ""sv, 60).a(host, laser, 86400));
    f.run(seconds(5));
    CHECK_EQ(f.news.size(), 1u);
    f.run(seconds(2));
    f.hear(message().txt(service, "\x01x", 60));
    REQUIRE(f.news.size() == 2);
    CHECK(f.news.back().what == service_change::moved);
  }
}

TEST_CASE("mdns-browse-none: one kind of address that is denied is asked for when that time is "
          "over, and the other in its own time") {
  for (const std::uint16_t denied : {dns::type_a, dns::type_aaaa}) {
    const std::uint16_t other_kind = denied == dns::type_a ? dns::type_aaaa : dns::type_a;
    follower f(with({.ipv6 = true})), plain(with({.ipv6 = true}));
    for (follower* one : {&f, &plain}) {
      one->hear(half().ptr(service, 86400).srv(service, host, 631, 86400));
      one->run(seconds(2040)); // the questions are half an hour apart by now
    }
    const instant heard = f.now;
    f.hear(message().has_only(host_name, {other_kind}), 66);
    for (follower* one : {&f, &plain})
      one->run(seconds(8000));
    const auto usual = plain.times(host_name, denied, heard);
    REQUIRE(usual.size() >= 2 && usual[0] < 120'000);
    CHECK(f.times(host_name, other_kind, heard) == plain.times(host_name, other_kind, heard));
    const auto times = f.times(host_name, denied, heard);
    REQUIRE(times.size() >= 2);
    CHECK_EQ(times[0], 120'000);
  }
}

TEST_CASE("mdns-browse-none: whoever says, unsays and repeats what a name has not brings no "
          "question sooner than twice the last pause (RFC 6762 5.2)") {
  std::mt19937_64 dice(3);
  const auto roll = [&](unsigned n) { return static_cast<unsigned>(dice() % n); };
  std::size_t asked = 0;
  for (int run = 0; run < 300; ++run) {
    follower f(with({.ipv6 = true, .texts = true}));
    // One service whose host has no address, and one that has no place.
    const dns::name lost = instance("Lost");
    f.hear(half().ptr(service, 86400).srv(service, host, 631, 86400).ptr(lost, 86400));
    const instant heard = f.now;
    while (f.now < heard + seconds(6000)) {
      const std::uint32_t ttl = std::array<std::uint32_t, 5>{0, 1, 5, 60, 120}[roll(5)];
      message m;
      if (roll(2) == 0)
        m.has_only(host_name,
                   {roll(2) == 0 ? dns::type_a : dns::type_txt,
                    roll(2) == 0 ? dns::type_aaaa : dns::type_txt},
                   ttl);
      else
        m.has_only(lost, {roll(2) == 0 ? dns::type_srv : dns::type_a}, ttl);
      f.hear(m, 1 + roll(3));
      f.run(milliseconds(roll(3) == 0 ? roll(300'000) : roll(3000)));
    }
    for (const auto& [name, type] :
         {std::pair(host_name, dns::type_a), std::pair(host_name, dns::type_aaaa),
          std::pair(lost, dns::type_srv), std::pair(lost, dns::type_txt)}) {
      const auto times = f.times(name, type, heard);
      asked += times.size();
      for (std::size_t i = 2; i < times.size(); ++i) // the times are cut to a millisecond
        REQUIRE(times[i] - times[i - 1] + 2 >=
                std::min(2 * (times[i - 1] - times[i - 2]), std::int64_t{3600'000}));
    }
  }
  CHECK(asked > 300u * 3 * 5);
}

TEST_CASE(
    "mdns-browse-none: a goodbye and a denial in one message hide nothing for longer than the "
    "goodbye alone") {
  for (const bool denies : {false, true}) {
    follower f(with({.texts = true}));
    f.hear(half()
               .ptr(service, 86400)
               .srv(service, host, 631, 86400)
               .a(host, laser, 86400)
               .txt(service, "\x01x", 86400));
    f.run(seconds(5));
    message forged;
    forged.a(host, laser, 0).txt(service, "\x01x", 0);
    if (denies)
      forged.has_only(host_name, {}).has_only(service, {dns::type_srv});
    f.hear(forged, 66);
    CHECK_EQ(text_of(f), "\x01x");
    const instant heard = f.now;
    f.run(milliseconds(1150));
    CHECK_EQ(how_often(f, host_name, dns::type_a, heard), 1u);
    CHECK_EQ(how_often(f, service, dns::type_txt, heard), 1u);
  }
}

TEST_CASE("mdns-browse-none: a message that gives a record, takes it back and denies it, again and "
          "again, brings neither questions nor news") {
  for (const bool is_text : {false, true}) {
    follower f(with({.texts = true}));
    f.hear(half()
               .ptr(service, 86400)
               .srv(service, host, 631, 86400)
               .a(host, laser, 86400)
               .txt(service, "\x01x", 86400));
    f.run(seconds(5));
    const instant heard = f.now;
    for (int i = 0; i < 77; ++i) {
      message m;
      if (is_text)
        m.txt(service, "\x01x")
            .txt(service, "\x01x", 0)
            .has_only(service, {})
            .has_only(service, {dns::type_srv, dns::type_txt});
      else
        m.a(host, laser)
            .a(host, laser, 0)
            .has_only(host_name, {})
            .has_only(host_name, {dns::type_a});
      f.hear(m, 66);
      f.run(milliseconds(130));
    }
    CHECK_EQ(how_often(f, service, dns::type_txt, heard), 0u);
    CHECK_EQ(how_often(f, host_name, dns::type_a, heard), 0u);
    CHECK_EQ(f.news.size(), 1u);
  }
}

TEST_CASE("mdns-browse-none: a pointer whose name has no place is left alone, and complete as soon "
          "as it says one") {
  for (const bool says_so : {false, true}) {
    follower f(with({.texts = true}));
    message m;
    m.ptr(service);
    if (says_so)
      m.has_only(service, {dns::type_txt});
    f.hear(m);
    const instant heard = f.now;
    f.run(seconds(100));
    CHECK_EQ(how_often(f, service, dns::type_srv, heard), says_so ? 0u : 7u);
    // The text, which it has, is asked for all the same: twice.
    CHECK_EQ(how_often(f, service, dns::type_txt, heard), 2u);
    f.hear(message().srv(service, host, 631));
    const instant placed = f.now;
    f.run(milliseconds(1500));
    CHECK(how_often(f, host_name, dns::type_a, placed) >= 1u);
    f.hear(message().a(host, laser).txt(service, "\x01x"));
    REQUIRE(f.news.size() == 1);
  }
}

TEST_CASE(
    "mdns-browse-none: what is known and alive is believed rather, in one message and later") {
  follower f(with({.ipv6 = true, .texts = true})), same(with({.ipv6 = true, .texts = true}));
  for (const bool denied : {false, true}) {
    follower& one = denied ? f : same;
    message m;
    if (denied) // before the records and after them
      m.has_only(host_name, {}).has_only(service, {});
    m.ptr(service).srv(service, host, 631).a(host, laser).txt(service, "\x01x");
    if (denied)
      m.has_only(host_name, {}).has_only(service, {});
    one.hear(m);
    one.run(seconds(10));
    if (denied)
      one.hear(message().has_only(host_name, {}).has_only(service, {}));
    CHECK_EQ(one.news.size(), 1u);
    CHECK_EQ(text_of(one), "\x01x");
    one.run(seconds(100)); // its questions before the end of a time
  }
  const instant start = instant{} + seconds(1000);
  for (const std::uint16_t type : {dns::type_a, dns::type_aaaa})
    CHECK_EQ(how_often(f, host_name, type, start), how_often(same, host_name, type, start));
  CHECK_EQ(how_often(f, service, dns::type_srv, start),
           how_often(same, service, dns::type_srv, start));
  CHECK(how_often(f, host_name, dns::type_a, start) >= 1u);
}

TEST_CASE("mdns-browse-none: it is taken back by a goodbye, by a record that is there now, and by "
          "a time away") {
  for (const int way : {0, 1, 2}) {
    follower f(with({.ipv6 = true}));
    f.hear(half().ptr(service, 86400).srv(service, host, 631, 86400).has_only(host_name, {}));
    f.run(seconds(5));
    const instant since = f.now;
    CHECK_EQ(how_often(f, host_name, dns::type_a, instant{}), 0u);
    if (way == 0)
      f.hear(message().has_only(host_name, {}, 0));
    else if (way == 1)
      f.hear(message().has_only(host_name, {dns::type_a, dns::type_aaaa}));
    else
      f.table.doubt(f.now, seconds(10));
    f.work();
    f.run(seconds(2));
    CHECK(how_often(f, host_name, dns::type_a, since) >= 1u);
    CHECK(how_often(f, host_name, dns::type_aaaa, since) >= 1u);
  }
}

TEST_CASE("mdns-browse-none: a place too is asked for once its denial says goodbye") {
  // A time to live with the top bit is none (RFC 2181 8).
  for (const std::uint32_t ttl : {120u, 0u, 0x80000001u}) {
    follower f(with({}));
    f.hear(message().ptr(service, 86400).has_only(service, {}));
    f.run(seconds(5));
    const instant since = f.now;
    f.hear(message().has_only(service, {}, ttl));
    f.run(seconds(2));
    CHECK_EQ(how_often(f, service, dns::type_srv, since), ttl == 120 ? 0u : 2u);
  }
}

TEST_CASE("mdns-browse-none: an address that ends is asked for again, though the host had said "
          "before that it has none") {
  follower f(with({}));
  f.hear(half().has_only(host_name, {}));
  f.run(seconds(1));
  f.hear(message().a(host, laser, 5)); // it lives for less than what was said
  REQUIRE(f.news.size() == 1);
  const instant heard = f.now;
  f.run(seconds(6));
  CHECK_EQ(f.news.size(), 2u);
  CHECK(how_often(f, host_name, dns::type_a, heard) >= 1u);
}

TEST_CASE("mdns-browse-none: names that nobody asked about take no memory, and a form that is not "
          "known hides nothing else in its message") {
  follower f(with({.ipv6 = true}));
  message strange;
  for (int i = 0; i < 50; ++i)
    strange.has_only(named(("other" + std::to_string(i) + ".local").c_str()), {});
  f.hear(strange);
  CHECK_EQ(f.blocks, 0);
  const std::byte block_one[] = {std::byte{0}, std::byte{1}, std::byte{1}, std::byte{0}};
  message m = half();
  m.record(host_name, dns::type_nsec, unique, 120, block_one).a(host, laser);
  m.record(host_name, dns::type_nsec, unique, 120, std::span(block_one).first(1)).a(host, other);
  f.hear(m);
  CHECK_EQ(f.news.size(), 1u);
  CHECK_EQ(f.table.stats().malformed, 0u);
}

TEST_CASE("mdns-browse-none: the types of an NSEC are read as the standard says, whatever comes") {
  std::mt19937_64 dice(1);
  const auto roll = [&](unsigned n) { return static_cast<unsigned>(dice() % n); };
  int read = 0, refused = 0;
  for (int i = 0; i < 200000; ++i) {
    std::vector<std::byte> data;
    for (unsigned n = roll(3); n > 0; --n) { // a name that is not the record's own, as may be
      const unsigned label = roll(20) == 0 ? 60 + roll(8) : 1 + roll(4);
      data.push_back(std::byte(label));
      data.insert(data.end(), label, std::byte{'x'});
    }
    if (roll(20) != 0)
      data.push_back(std::byte{0});
    data.push_back(std::byte(roll(15) == 0 ? 1 : 0));
    const unsigned length = roll(8) == 0 ? 30 + roll(5) : roll(8);
    data.push_back(std::byte(length));
    for (unsigned n = length + (roll(8) == 0 ? roll(3) : 0); n > 0; --n)
      data.push_back(std::byte(roll(256)));
    if (roll(10) == 0)
      data.resize(roll(static_cast<unsigned>(data.size()) + 1));
    // A block of its own, so that a byte too far is found.
    const std::size_t before = roll(3);
    const auto message = std::make_unique<std::byte[]>(before + data.size());
    if (!data.empty())
      std::memcpy(message.get() + before, data.data(), data.size());
    const std::span<const std::byte> whole(message.get(), before + data.size());
    const auto there = types_there::read(whole, whole.subspan(before));
    const auto right = says(data, 0);
    REQUIRE(there.has_value() == right.has_value());
    ++(there ? read : refused);
    if (there)
      for (std::uint16_t type = 0; type < 300; ++type)
        REQUIRE(there->has(type) == *says(data, type));
  }
  CHECK(read > 10000 && refused > 10000);
}

TEST_CASE("mdns-browse-none: a compressed name in an NSEC takes two bytes, and one that points "
          "nowhere is refused") {
  // At 0 the name "a", at 3 the data: a pointer to it, and a block with type 1.
  const auto read = [](std::uint8_t target) {
    const std::uint8_t bytes[] = {1, 'a', 0, 0xc0, target, 0, 1, 0x40};
    const auto message = std::as_bytes(std::span(bytes));
    const auto there = types_there::read(message, message.subspan(3));
    return there ? (there->has(dns::type_a) ? 1 : 0) : -1;
  };
  CHECK_EQ(read(0), 1);
  CHECK_EQ(read(3), -1); // itself
  CHECK_EQ(read(9), -1);
}
