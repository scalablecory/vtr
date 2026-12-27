// What a service_browser knows (detail/service_book.hpp), without a network: time is a number here,
// and the test writes what the neighbors say. And service.hpp: texts and web addresses.
#include <vtr/neighbors/detail/service_book.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <memory>
#include <new>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/mdns/testing/browse_messages.hpp>
#include <vtr/neighbors/service.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using mdns::testing::instance;
using mdns::testing::message;
using lines = std::vector<std::string>;

namespace {

// Counts what is out, and refuses the `refuse`th block from now, once.
struct counting_memory {
  int* out;
  int* refuse;
  void* allocate(std::size_t n, std::size_t align) noexcept {
    if (*refuse > 0 && --*refuse == 0)
      return nullptr;
    ++*out;
    return ::operator new(n, std::align_val_t{align < 16 ? 16 : align}, std::nothrow);
  }
  void deallocate(void* p, std::size_t, std::size_t align) noexcept {
    --*out;
    ::operator delete(p, std::align_val_t{align < 16 ? 16 : align});
  }
};

// 10.0.`number`.1, and with `six` an address of IPv6's own.
net::link_info link(unsigned number, bool six = false) {
  net::link_info out{.number = number,
                     .ipv4 =
                         io::ipv4_address::from_octets(10, 0, static_cast<std::uint8_t>(number), 1),
                     .ipv4_prefix = 24};
  if (six) {
    out.ipv6[0] = io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 1);
    out.ipv6_prefix[0] = 64;
    out.ipv6_count = 1;
  }
  return out;
}
constexpr io::ipv6_address fe80_7 = io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 7);
io::ipv4_address on_link(unsigned number, std::uint8_t last) {
  return io::ipv4_address::from_octets(10, 0, static_cast<std::uint8_t>(number), last);
}

struct reader {
  int blocks = 0, refuse = 0;
  time::instant now = time::instant{} + time::seconds(1000);
  net::detail::service_book<counting_memory> book;

  explicit reader(const net::service_kind& kind = "_ipp._tcp", std::uint32_t most = mdns::no_limit)
      : book(kind, most, {1, 2}, counting_memory{&blocks, &refuse}) {}

  std::size_t open(const net::link_info& there) { return book.open(there, now); }
  // It comes from `host` on the link, or from fe80::7.
  void hear(std::size_t at, message what, const net::link_info& from, bool six = false,
            std::uint8_t host = 7) {
    const auto view = what.bytes();
    const auto copy = std::make_unique<std::byte[]>(view.size()); // of that size, for ASan
    std::memcpy(copy.get(), view.data(), view.size());
    book.heard(at, {copy.get(), view.size()},
               six ? fe80_7 : io::ipv6_address::mapped(on_link(from.number, host)), now);
  }
  // Up to now, in pieces.
  void work() {
    for (int pieces = 0; !book.work(now, 3); ++pieces)
      REQUIRE(pieces < 100000);
  }
  lines news(bool all = false) {
    lines out;
    work();
    while (const auto one = book.take_news(all)) {
      out.push_back(std::string(describe(one->what)) + " " + one->name + " " +
                    io::text(one->address).c_str());
      REQUIRE(out.size() < 100);
    }
    return out;
  }
  // The same, half a second later: whatever may still come is waited for no longer.
  lines settled() {
    now = now + time::milliseconds(500);
    return news();
  }
  // What the program is told in that time. It looks when next_news() says so, and nobody answers
  // the questions of that link.
  lines run(std::size_t at, time::duration how_long) {
    lines told;
    const time::instant end = now + how_long;
    std::byte room[1472];
    for (int wakes = 0;; ++wakes) {
      REQUIRE(wakes < 10000);
      const time::instant due = std::min(book.next_question(at, now), book.next_news(now));
      if (due > end)
        break;
      now = std::max(now, due);
      while (book.write_question(at, room, now).size != 0) {
      }
      if (book.next_news(now) <= now)
        for (std::string& line : news())
          told.push_back(std::move(line));
    }
    now = end;
    return told;
  }
  std::size_t there() {
    std::size_t count = 0;
    work();
    book.each([&](const net::service&) { ++count; });
    return count;
  }
};

constexpr std::string_view no_text{"\0", 1}; // as a service says that it has none (RFC 6763 6.1)
message printer(const char* label, const char* host, io::ipv4_address address,
                std::string_view text = no_text) {
  return message().printer(label, host, address).txt(instance(label), text);
}
// Data of a TXT record.
std::string strings(std::initializer_list<std::string_view> all) {
  std::string out;
  for (const std::string_view each : all) {
    out += static_cast<char>(each.size());
    out += each;
  }
  return out;
}

} // namespace

TEST_CASE("book: one name at one host on two links is one service, at two hosts it is two") {
  reader r;
  const auto one = r.open(link(1)), two = r.open(link(2));
  r.hear(one, printer("Laser", "laser.local", on_link(1, 9)), link(1));
  r.hear(two, printer("LASER", "Laser.local", on_link(2, 9)), link(2)); // (RFC 6762 16)
  CHECK(r.news() == lines{"found Laser 10.0.1.9:631"});
  r.hear(two, printer("Laser", "attic.local", on_link(2, 8)), link(2), false, 8);
  CHECK_EQ(r.there(), 1u); // on that link the name is the one that it knows already

  reader other;
  const auto a = other.open(link(1)), b = other.open(link(2));
  other.hear(a, printer("Laser", "laser.local", on_link(1, 9)), link(1));
  other.hear(b, printer("Laser", "attic.local", on_link(2, 8)), link(2));
  CHECK(other.news() == lines{"found Laser 10.0.1.9:631", "found Laser 10.0.2.8:631"});
  CHECK_EQ(other.there(), 2u);
}

TEST_CASE("book: two services that turn out to be one are one, and the other is told as gone") {
  reader r;
  const auto one = r.open(link(1)), two = r.open(link(2));
  r.hear(one, printer("Laser", "laser.local", on_link(1, 9)), link(1));
  r.hear(two, printer("Laser", "laser-2.local", on_link(2, 9)), link(2));
  CHECK_EQ(r.news().size(), 2u);
  // It has its name back on the second link.
  r.now = r.now + time::seconds(2); // what replaces an older record comes later (RFC 6762 10.2)
  r.hear(two, message().srv(instance("Laser"), "laser.local", 631).a("laser.local", on_link(2, 9)),
         link(2));
  const auto told = r.settled();
  CHECK_EQ(r.there(), 1u);
  std::size_t gone = 0;
  for (const std::string& line : told)
    gone += line.starts_with("gone ") ? 1 : 0;
  CHECK_EQ(gone, 1u);
  // The one that stays goes when it has gone from both.
  r.hear(one, message().ptr(instance("Laser"), 0), link(1));
  r.now = r.now + time::seconds(2);
  (void)r.news();
  CHECK_EQ(r.there(), 1u);
  r.hear(two, message().ptr(instance("Laser"), 0), link(2));
  r.now = r.now + time::seconds(2);
  CHECK_EQ(r.news().size(), 1u);
  CHECK_EQ(r.there(), 0u);
}

TEST_CASE("book: a service waits half a second for a better address, and is told once") {
  reader r;
  const auto at = r.open(link(1, true));
  const io::ipv6_address local = fe80_7;
  const auto announce = [&] {
    const auto name = instance("Laser");
    return message().ptr(name).srv(name, "laser.local", 631).txt(name, no_text);
  };
  r.hear(at, announce().aaaa("laser.local", local), link(1), true);
  CHECK(r.news().empty());
  const time::instant due = r.book.next_news(r.now);
  CHECK(due > r.now);
  CHECK(due <= r.now + time::milliseconds(500));
  r.now = r.now + time::milliseconds(100);
  r.hear(at, announce().a("laser.local", on_link(1, 9)), link(1));
  CHECK(r.news() == lines{"found Laser 10.0.1.9:631"});
  CHECK(r.settled().empty());

  reader alone; // nothing better comes
  const auto there = alone.open(link(1, true));
  alone.hear(there, announce().aaaa("laser.local", local), link(1), true);
  CHECK(alone.news().empty());
  CHECK(alone.settled() == lines{"found Laser [fe80::7%1]:631"});
}

TEST_CASE("book: of a printer's services the first type of the kind is the one") {
  reader r(net::kind::printers);
  const auto at = r.open(link(1));
  const auto of = [](const char* type, std::uint16_t port) {
    const auto name = instance("Laser", type);
    return message()
        .ptr(name, 4500, type)
        .srv(name, "laser.local", port)
        .txt(name, no_text)
        .a("laser.local", on_link(1, 9));
  };
  r.hear(at, of("_printer._tcp.local", 515), link(1));
  CHECK(r.news().empty());
  r.hear(at, of("_pdl-datastream._tcp.local", 9100), link(1));
  r.hear(at, of("_ipp._tcp.local", 0), link(1)); // a flagship: it does not have IPP (RFC 6763 8)
  CHECK(r.settled() == lines{"found Laser 10.0.1.9:9100"});
  r.hear(at, of("_ipp._tcp.local", 631), link(1));
  CHECK(r.news() == lines{"changed Laser 10.0.1.9:631"});
  CHECK_EQ(r.there(), 1u);
}

TEST_CASE("book: a service that says something else of itself has changed, and only then") {
  reader r;
  const auto at = r.open(link(1));
  const auto says = [](std::string_view text) {
    return printer("Laser", "laser.local", on_link(1, 9), text);
  };
  r.hear(at, says(strings({"ty=Model 5", "bad=\x1b[2J"})), link(1));
  CHECK_EQ(r.news().size(), 1u);
  std::optional<net::service> kept;
  r.book.each([&](const net::service& one) { kept = one; });
  REQUIRE(kept);
  CHECK(kept->text["TY"] == "Model 5");
  CHECK(kept->text["bad"] == "?[2J");
  CHECK(kept->text.raw("bad") == "\x1b[2J");
  CHECK(!kept->text["color"]);
  r.now = r.now + time::seconds(2);
  r.hear(at, says(strings({"ty=Model 5", "bad=\x1b[2J"})), link(1));
  CHECK(r.news().empty());
  r.now = r.now + time::seconds(2);
  r.hear(at, says(strings({"ty=Model 6"})), link(1));
  CHECK(r.news() == lines{"changed Laser 10.0.1.9:631"});
  CHECK(kept->text["ty"] == "Model 5"); // what the program holds stays as it was
  r.book.each([&](const net::service& one) { CHECK(one.text["ty"] == "Model 6"); });
}

TEST_CASE("book: who found no place is found when one goes") {
  reader r("_ipp._tcp", 1);
  const auto one = r.open(link(1)), two = r.open(link(2));
  r.hear(one, printer("Laser", "laser.local", on_link(1, 9)), link(1));
  r.hear(two, printer("Inkjet", "inkjet.local", on_link(2, 9)), link(2));
  CHECK(r.news() == lines{"found Laser 10.0.1.9:631"});
  CHECK(r.book.stats().left_out > 0);
  r.hear(one, message().ptr(instance("Laser"), 0), link(1));
  r.now = r.now + time::seconds(2);
  CHECK(r.news() == (lines{"gone Laser 10.0.1.9:631", "found Inkjet 10.0.2.9:631"}));
}

TEST_CASE("book: a link that went makes room for the seventeenth, and sixteen are the most") {
  reader r;
  std::vector<std::size_t> at;
  for (unsigned i = 1; i <= net::max_links; ++i)
    at.push_back(r.open(link(i)));
  bool refused = false;
  try {
    (void)r.open(link(17));
  } catch (const out_of_space&) {
    refused = true;
  }
  CHECK(refused);
  r.hear(at[3], printer("Laser", "laser.local", on_link(4, 9)), link(4));
  CHECK_EQ(r.news().size(), 1u);
  r.book.close(at[3], r.now);
  CHECK_EQ(r.there(), 1u); // for ten seconds
  CHECK_EQ(r.open(link(17)), at[3]);
  CHECK(r.news() == lines{"gone Laser 10.0.4.9:631"});
}

TEST_CASE("book: a link that comes back within ten seconds asks, and loses what is silent") {
  reader r;
  const auto at = r.open(link(1));
  std::byte room[1472];
  r.now = r.now + time::seconds(1);
  CHECK(r.book.write_question(at, room, r.now).size > 0);
  r.hear(at, printer("Laser", "laser.local", on_link(1, 9)), link(1));
  CHECK_EQ(r.news().size(), 1u);
  r.book.close(at, r.now);
  r.now = r.now + time::seconds(3);
  CHECK_EQ(r.open(link(1)), at);
  CHECK(r.book.next_question(at, r.now) <= r.now + time::seconds(1));
  CHECK(r.news().empty());
  r.now = r.now + time::seconds(10);
  CHECK(r.news() == lines{"gone Laser 10.0.1.9:631"});
}

TEST_CASE("book: each block of memory that is refused is asked for again, and none is lost") {
  int left = -1;
  for (int nth = 1; nth <= 20; ++nth) {
    reader r(net::kind::printers);
    r.refuse = nth;
    const auto one = link(1, true);
    std::optional<std::size_t> at;
    for (int tries = 0; !at; ++tries) {
      REQUIRE(tries < 2);
      try {
        at = r.open(one);
      } catch (const out_of_space&) {
        CHECK(r.book.stats().no_memory > 0);
      }
    }
    // A printer says it every few minutes, or when it is asked.
    for (int said = 0; said < 2; ++said) {
      r.hear(*at, printer("Laser", "laser.local", on_link(1, 9)), one);
      (void)r.settled();
    }
    r.now = r.now + time::seconds(1); // what was refused is asked for again
    CHECK_EQ(r.there(), 1u);
    if (nth == 1)
      left = r.blocks;
    CHECK_EQ(r.blocks, left);
  }
}

TEST_CASE(
    "book: a service without a text is told when that was asked for twice, and next_news says "
    "when") {
  reader r;
  const auto at = r.open(link(1));
  r.hear(at, message().printer("Laser", "laser.local", on_link(1, 9)), link(1));
  CHECK(r.news().empty());
  CHECK(r.run(at, time::seconds(5)) == lines{"found Laser 10.0.1.9:631"});
}

TEST_CASE("book: memory that was refused is asked for again a second later, with nobody's help") {
  int refused = 0;
  for (int nth = 1; nth <= 4; ++nth) {
    reader r;
    const auto at = r.open(link(1));
    r.hear(at, printer("Laser", "laser.local", on_link(1, 9)), link(1));
    r.refuse = nth;
    if (!r.news().empty())
      continue;
    ++refused;
    CHECK(r.book.next_news(r.now) <= r.now + time::seconds(1));
    CHECK(r.run(at, time::seconds(2)) == lines{"found Laser 10.0.1.9:631"});
  }
  CHECK_EQ(refused, 2); // the group, and the service
}

TEST_CASE("book: of a host's addresses the one is taken that is in this computer's network") {
  const auto docker = io::ipv4_address::from_octets(172, 17, 0, 1);
  const auto by_itself = io::ipv4_address::from_octets(169, 254, 9, 9);
  const auto name = instance("Laser");
  const auto place = [&] {
    return message().ptr(name).srv(name, "laser.local", 631).txt(name, no_text);
  };
  net::link_info six = link(1, true);
  six.ipv6[1] = io::ipv6_address::from_groups(0x2001, 0xdb8, 1, 0, 0, 0, 0, 1);
  six.ipv6_prefix[1] = 64;
  six.ipv6_count = 2;
  net::link_info six_alone = six;
  six_alone.ipv4 = {};
  const auto elsewhere = io::ipv6_address::from_groups(0xfd00, 0x99, 1, 0, 0, 0, 0, 9);
  const auto near = io::ipv6_address::from_groups(0x2001, 0xdb8, 1, 0, 0, 0, 0, 9);
  const struct {
    net::link_info link;
    message said;
    const char* found;
  } cases[] = {
      {link(1), place().a("laser.local", docker).a("laser.local", on_link(1, 9)), "10.0.1.9:631"},
      {link(1), place().a("laser.local", by_itself).a("laser.local", docker), "172.17.0.1:631"},
      {six_alone, place().aaaa("laser.local", elsewhere).aaaa("laser.local", near),
       "[2001:db8:1::9]:631"},
      {six, place().a("laser.local", docker).aaaa("laser.local", near), "[2001:db8:1::9]:631"},
      // Good on a link alone: IPv6's is good on this one.
      {six, place().a("laser.local", by_itself).aaaa("laser.local", fe80_7), "[fe80::7%1]:631"},
      {link(1), place().a("laser.local", by_itself), "169.254.9.9:631"},
  };
  for (const auto& one : cases) {
    reader r;
    const auto at = r.open(one.link);
    r.hear(at, one.said, one.link, one.link.ipv6_count != 0);
    CHECK(r.news(true) == lines{std::string("found Laser ") + one.found});
  }
}

TEST_CASE("book: the address that is taken goes, and another of the host takes its place at once") {
  reader r;
  const auto at = r.open(link(1));
  r.hear(at, printer("Laser", "laser.local", on_link(1, 9)), link(1));
  CHECK_EQ(r.news().size(), 1u);
  r.now = r.now + time::seconds(2);
  r.hear(at, message().a("laser.local", on_link(1, 10)), link(1)); // that is all it has now
  CHECK(r.news() == lines{"changed Laser 10.0.1.10:631"});
  CHECK(r.run(at, time::seconds(5)).empty());
  // One that is as good beside it changes nothing, whichever is said first.
  r.hear(at,
         message()
             .a("laser.local", on_link(1, 11), 120, mdns::testing::shared)
             .a("laser.local", on_link(1, 10), 120, mdns::testing::shared),
         link(1));
  CHECK(r.news().empty());
}

TEST_CASE("book: two machines of one name on a link are two when neither host nor address is the "
          "same") {
  const auto of = [](const char* type, const char* host, io::ipv4_address a, std::uint16_t port) {
    const auto name = instance("HP LaserJet", type);
    return message().ptr(name, 4500, type).srv(name, host, port).txt(name, no_text).a(host, a);
  };
  const auto ipp = [&](const char* host, io::ipv4_address a) {
    return of("_ipp._tcp.local", host, a, 631);
  };
  const auto raw = [&](const char* host, io::ipv4_address a) {
    return of("_pdl-datastream._tcp.local", host, a, 9100);
  };
  reader r(net::kind::printers);
  const auto at = r.open(link(1));
  r.hear(at, ipp("mac.local", on_link(1, 20)), link(1));
  r.hear(at, raw("npi1234.local", on_link(1, 9)), link(1));
  CHECK(r.news(true) ==
        (lines{"found HP LaserJet 10.0.1.20:631", "found HP LaserJet 10.0.1.9:9100"}));

  reader address(net::kind::printers);
  const auto there = address.open(link(1));
  address.hear(there, ipp("laser.local", on_link(1, 9)), link(1));
  address.hear(there, raw("npi1234.local", on_link(1, 9)), link(1));
  CHECK(address.news(true) == lines{"found HP LaserJet 10.0.1.9:631"});
}

TEST_CASE("book: one service becomes two when its host on one link gets a name of its own") {
  reader r;
  const auto one = r.open(link(1)), two = r.open(link(2));
  r.hear(one, printer("Laser", "printer.local", on_link(1, 9)), link(1));
  r.hear(two, printer("Laser", "printer.local", on_link(2, 9)), link(2));
  CHECK(r.news() == lines{"found Laser 10.0.1.9:631"});
  r.now = r.now + time::seconds(2);
  r.hear(two, message().srv(instance("Laser"), "attic.local", 631).a("attic.local", on_link(2, 9)),
         link(2));
  CHECK(r.news(true) == lines{"found Laser 10.0.2.9:631"});
  CHECK_EQ(r.there(), 2u);
}

TEST_CASE("book: a printer that turns out to be one the program knows is not told of as found") {
  reader r;
  const auto six = link(1, true), four = link(2);
  net::link_info six_alone = six;
  six_alone.ipv4 = {};
  const auto one = r.open(six_alone), two = r.open(four);
  const auto name = instance("Laser");
  r.hear(one,
         message()
             .ptr(name)
             .srv(name, "laser-2.local", 631)
             .txt(name, no_text)
             .aaaa("laser-2.local", fe80_7),
         six, true);
  CHECK(r.news().empty()); // it may get a better address: the program is not told yet
  r.now = r.now + time::milliseconds(50);
  r.hear(two, printer("Laser", "laser.local", on_link(2, 9)), four);
  CHECK(r.news() == lines{"found Laser 10.0.2.9:631"});
  r.now = r.now + time::milliseconds(300);
  r.hear(two, message().srv(name, "laser-2.local", 631, 120, mdns::testing::shared), four);
  // The first gets the name of the second: the older one has not been told of, and is no more.
  r.now = r.now + time::milliseconds(900);
  r.hear(one, message().srv(name, "laser.local", 631).aaaa("laser.local", fe80_7), six, true);
  const auto told = r.news(true);
  CHECK_EQ(std::ranges::count_if(told, [](const auto& s) { return s.starts_with("gone"); }),
           std::ranges::count_if(told, [](const auto& s) { return s.starts_with("found"); }));
  CHECK_EQ(r.there(), 1u);
  CHECK(told.empty() || !told.back().starts_with("gone"));
}

TEST_CASE("book: of two that become one, the end of one is told before what is left") {
  reader r;
  const auto one = r.open(link(1)), two = r.open(link(2));
  r.hear(one, printer("Laser", "laser-2.local", on_link(1, 9)), link(1));
  r.hear(two, printer("Laser", "laser.local", on_link(2, 9)), link(2));
  CHECK_EQ(r.news().size(), 2u);
  r.now = r.now + time::seconds(2);
  r.hear(one, message().srv(instance("Laser"), "laser.local", 631).a("laser.local", on_link(1, 9)),
         link(1));
  // Who keeps a list by names has one Laser after this, and not none.
  CHECK(r.news() == (lines{"gone Laser 10.0.2.9:631", "changed Laser 10.0.1.9:631"}));
}

TEST_CASE("book: another network's printer of the same name is another one") {
  reader r;
  const auto home = r.open(link(1));
  r.hear(home, printer("Laser", "home.local", on_link(1, 9)), link(1));
  CHECK_EQ(r.news().size(), 1u);
  r.book.close(home, r.now);
  r.now = r.now + time::seconds(11); // nobody has looked meanwhile
  const auto office = r.open(link(2));
  r.hear(office, printer("Laser", "office.local", on_link(2, 9)), link(2));
  CHECK(r.news() == (lines{"gone Laser 10.0.1.9:631", "found Laser 10.0.2.9:631"}));
}

TEST_CASE("book: the most services are printers, whatever each has, and one server can have all") {
  reader r(net::kind::printers, 4);
  const auto at = r.open(link(1));
  for (const char* label : {"A", "B", "C", "D"})
    for (const char* type : {"_printer._tcp.local", "_pdl-datastream._tcp.local",
                             "_ipps._tcp.local", "_ipp._tcp.local"}) {
      const auto name = instance(label, type);
      r.hear(at,
             message()
                 .ptr(name, 4500, type)
                 .srv(name, "cups.local", 631)
                 .txt(name, no_text)
                 .a("cups.local", on_link(1, 9)),
             link(1));
    }
  CHECK_EQ(r.news(true).size(), 4u);
  CHECK_EQ(r.book.stats().left_out, 0u);
}

TEST_CASE("book: a service that found no place is counted once, however often one looks") {
  reader r("_ipp._tcp", 1);
  const auto one = r.open(link(1)), two = r.open(link(2));
  r.hear(one, printer("Laser", "laser.local", on_link(1, 9)), link(1));
  r.hear(two, printer("Inkjet", "inkjet.local", on_link(2, 9)), link(2));
  CHECK_EQ(r.news().size(), 1u);
  CHECK_EQ(r.book.stats().left_out, 1u);
  for (int i = 0; i < 100; ++i) {
    r.now = r.now + time::seconds(2);
    const std::string text = strings({i % 2 == 0 ? "a=1" : "a=2"});
    r.hear(one, printer("Laser", "laser.local", on_link(1, 9), text), link(1));
    r.hear(two, printer("Inkjet", "inkjet.local", on_link(2, 9), text), link(2));
    CHECK_EQ(r.news().size(), 1u);
  }
  CHECK_EQ(r.book.stats().left_out, 1u);
}

TEST_CASE("book: a source with more than half of the places on several links makes room for "
          "another") {
  reader r("_ipp._tcp", 4);
  const auto one = r.open(link(1)), two = r.open(link(2));
  for (const char* label : {"A", "B", "C", "D"})
    r.hear(one, printer(label, "cups.local", on_link(1, 9)), link(1));
  CHECK_EQ(r.news().size(), 4u);
  r.hear(two, printer("Laser", "laser.local", on_link(2, 9)), link(2));
  CHECK(r.news() == (lines{"gone D 10.0.1.9:631", "found Laser 10.0.2.9:631"}));
  CHECK_EQ(r.there(), 4u);
  r.hear(two, message().ptr(instance("Laser"), 0), link(2)); // it goes: the place is D's again
  r.now = r.now + time::seconds(2);
  CHECK(r.news() == (lines{"gone Laser 10.0.2.9:631", "found D 10.0.1.9:631"}));
}

TEST_CASE("book: a free place goes to whoever is there, also when the first that waits has gone") {
  reader r("_ipp._tcp", 1);
  const auto one = r.open(link(1)), two = r.open(link(2)), three = r.open(link(3));
  r.hear(one, printer("A", "a.local", on_link(1, 9)), link(1));
  CHECK_EQ(r.news().size(), 1u);
  r.hear(two, printer("B", "b.local", on_link(2, 9)), link(2));
  r.hear(three, printer("C", "c.local", on_link(3, 9)), link(3));
  CHECK(r.news().empty());
  r.hear(one, message().ptr(instance("A"), 0), link(1));
  r.hear(two, message().ptr(instance("B"), 0), link(2));
  r.now = r.now + time::seconds(2);
  CHECK(r.news() == (lines{"gone A 10.0.1.9:631", "found C 10.0.3.9:631"}));
}

TEST_CASE("book: a printer that the program knows keeps its better service when others fill the "
          "places") {
  reader r(net::service_kind{{"_ipp._tcp", "_printer._tcp"}}, 1);
  const auto at = r.open(link(1));
  const auto says = [&](const char* label, const char* type, std::uint16_t port,
                        std::uint8_t host) {
    const auto name = instance(label, type);
    const std::string its = std::string(label) + ".local";
    r.hear(at,
           message()
               .ptr(name, 4500, type)
               .srv(name, its.c_str(), port)
               .txt(name, no_text)
               .a(its.c_str(), on_link(1, host)),
           link(1));
    r.work();
  };
  says("Known", "_printer._tcp.local", 515, 9);
  CHECK(r.settled() == lines{"found Known 10.0.1.9:515"});
  for (int i = 0; i < 20; ++i)
    says(("New" + std::to_string(i)).c_str(), "_ipp._tcp.local", 631, 10);
  CHECK(r.settled().empty());
  CHECK(r.book.stats().left_out > 0); // the tables are full
  says("Known", "_ipp._tcp.local", 631, 9);
  CHECK(r.settled() == lines{"changed Known 10.0.1.9:631"});
}

TEST_CASE("book: a service counts for who announces it now, not for who did before") {
  reader r("_ipp._tcp", 2);
  const auto one = r.open(link(1)), two = r.open(link(2)), three = r.open(link(3));
  r.hear(one, printer("A", "a.local", on_link(1, 9)), link(1));
  r.hear(two, printer("A", "a.local", on_link(2, 9)), link(2));
  r.hear(one, printer("B", "b.local", on_link(1, 10)), link(1));
  CHECK_EQ(r.news().size(), 2u);
  r.hear(one, message().ptr(instance("A"), 0), link(1));
  r.now = r.now + time::seconds(2);
  CHECK(r.news() == lines{"changed A 10.0.2.9:631"});
  // Each of two senders has one place of two: nobody has too many.
  r.hear(three, printer("C", "c.local", on_link(3, 9)), link(3));
  CHECK(r.news().empty());
  CHECK_EQ(r.there(), 2u);
}

TEST_CASE(
    "book: a printer whose host gets another name keeps its place, however fresh the old name "
    "is") {
  reader r("_ipp._tcp", 1);
  const auto at = r.open(link(1));
  r.hear(at, printer("Laser", "old.local", on_link(1, 9)), link(1));
  r.hear(at, printer("Hall", "hall.local", on_link(1, 10)), link(1), false, 10);
  CHECK(r.news() == lines{"found Laser 10.0.1.9:631"});
  r.now = r.now + time::milliseconds(500);
  r.hear(at, message().a("old.local", on_link(1, 9), 0), link(1)); // (RFC 6762 10.1)
  r.hear(at, printer("Laser", "new.local", on_link(1, 9)), link(1));
  CHECK(r.news() == lines{"changed Laser 10.0.1.9:631"});
  r.now = r.now + time::seconds(2);
  CHECK(r.news().empty());
}

TEST_CASE("book: a printer that found no memory is asked for within two seconds, whichever block "
          "was refused") {
  int refused = 0;
  for (int nth = 1; nth <= 9; ++nth) {
    reader r;
    const auto at = r.open(link(1));
    (void)r.run(at, time::minutes(20)); // the next question for the type is minutes away
    const auto asked = r.book.stats().questions;
    r.refuse = nth;
    r.hear(at, printer("Laser", "laser.local", on_link(1, 9)), link(1));
    const auto told = r.run(at, time::seconds(2));
    if (r.refuse != 0)
      break; // it takes no more blocks than that
    ++refused;
    if (told.empty())
      CHECK(r.book.stats().questions > asked);
    r.hear(at, printer("Laser", "laser.local", on_link(1, 9)), link(1));
    (void)r.run(at, time::seconds(2));
    CHECK_EQ(r.there(), 1u);
  }
  CHECK(refused >= 6); // sender, service, host, address, text, group, entry
}

TEST_CASE("book: of two that become one the program keeps the one that it knows") {
  reader r;
  net::link_info six = link(1, true);
  six.ipv4 = {};
  const auto one = r.open(six), two = r.open(link(2));
  const auto name = instance("Laser");
  const auto over_six = [&](const char* host) {
    r.hear(one, message().ptr(name).srv(name, host, 631).txt(name, no_text).aaaa(host, fe80_7), six,
           true);
  };
  over_six("laser-2.local"); // the older one, which waits for a better address
  r.now = r.now + time::milliseconds(50);
  r.hear(two, printer("Laser", "laser.local", on_link(2, 9)), link(2));
  CHECK(r.news() == lines{"found Laser 10.0.2.9:631"});
  r.now = r.now + time::milliseconds(50);
  over_six("laser.local");
  CHECK(r.news(true).empty());
  CHECK_EQ(r.there(), 1u);
}

TEST_CASE("book: an address that comes back does not take the place of one that is as good") {
  reader r;
  const auto at = r.open(link(1));
  const auto both = [] {
    return message().a("laser.local", on_link(1, 9)).a("laser.local", on_link(1, 5));
  };
  r.hear(at, printer("Laser", "laser.local", on_link(1, 9)), link(1));
  r.hear(at, both(), link(1));
  CHECK(r.news() == lines{"found Laser 10.0.1.9:631"});
  r.now = r.now + time::seconds(2);
  r.hear(at, message().a("laser.local", on_link(1, 9), 0), link(1));
  CHECK(r.news() == lines{"changed Laser 10.0.1.5:631"});
  r.now = r.now + time::milliseconds(300);
  r.hear(at, both(), link(1));
  CHECK(r.news().empty());
}

TEST_CASE("book: who has one name with a service that lost its place is told again after its end") {
  reader r("_ipp._tcp", 4);
  const auto one = r.open(link(1)), two = r.open(link(2)), three = r.open(link(3));
  r.hear(two, printer("D", "other.local", on_link(2, 9)), link(2));
  CHECK_EQ(r.news().size(), 1u);
  for (const char* label : {"A", "B", "D"}) {
    r.hear(one, printer(label, "cups.local", on_link(1, 9)), link(1));
    CHECK_EQ(r.news().size(), 1u);
  }
  r.hear(three, printer("Laser", "laser.local", on_link(3, 9)), link(3));
  // Who keeps a list by names has a D after this.
  CHECK(r.news() ==
        (lines{"gone D 10.0.1.9:631", "found Laser 10.0.3.9:631", "changed D 10.0.2.9:631"}));
}

TEST_CASE("book: a sender with half of the places keeps them, and one with more gives one") {
  for (const bool more : {false, true}) {
    reader r("_ipp._tcp", 4);
    const auto one = r.open(link(1)), two = r.open(link(2)), three = r.open(link(3));
    for (const char* label : {"A", "B"})
      r.hear(one, printer(label, "a.local", on_link(1, 9)), link(1));
    if (more)
      r.hear(one, printer("C", "a.local", on_link(1, 9)), link(1));
    else
      r.hear(two, printer("C", "c.local", on_link(2, 9)), link(2));
    r.hear(two, printer("D", "c.local", on_link(2, 9)), link(2));
    CHECK_EQ(r.news().size(), 4u);
    r.hear(three, printer("Laser", "laser.local", on_link(3, 9)), link(3));
    CHECK(r.news() == (more ? lines{"gone C 10.0.1.9:631", "found Laser 10.0.3.9:631"} : lines{}));
    CHECK_EQ(r.there(), 4u);
  }
}

TEST_CASE("book: one that went and came back before the program looked is no news") {
  reader r;
  const auto at = r.open(link(1));
  const auto laser = [] { return printer("Laser", "laser.local", on_link(1, 9)); };
  r.hear(at, laser(), link(1));
  CHECK_EQ(r.news().size(), 1u);
  for (const bool looks : {false, true}) {
    r.hear(at, message().ptr(instance("Laser"), 0), link(1));
    r.now = r.now + time::seconds(2);
    r.work();
    CHECK_EQ(r.there(), 0u);
    if (looks)
      CHECK(r.news() == lines{"gone Laser 10.0.1.9:631"});
    r.hear(at, laser(), link(1));
    CHECK(r.news() == (looks ? lines{"found Laser 10.0.1.9:631"} : lines{}));
  }
}

TEST_CASE("book: who gets a place is asked for its other ways, which had found none") {
  reader r("_ipp._tcp", 1);
  net::link_info six = link(2, true);
  six.ipv4 = {};
  const auto one = r.open(link(1)), two = r.open(six);
  (void)r.run(two, time::minutes(20)); // the next question for the type is minutes away
  const auto over_six = [&](const char* label, const char* host, const io::ipv6_address& at) {
    const auto name = instance(label);
    r.hear(two, message().ptr(name).srv(name, host, 631).txt(name, no_text).aaaa(host, at), six,
           true);
  };
  // It has the table's one place, and is no service: nobody can say on which link this address is.
  over_six("Odd", "odd.local", io::ipv6_address::from_groups(0xfe80, 1, 0, 0, 0, 0, 0, 8));
  CHECK(r.run(two, time::seconds(5)).empty());
  over_six("Laser", "laser.local", fe80_7);
  CHECK(r.news().empty());
  CHECK(r.book.next_question(two, r.now) > r.now + time::seconds(30));
  r.hear(one, printer("Laser", "laser.local", on_link(1, 9)), link(1));
  CHECK(r.news() == lines{"found Laser 10.0.1.9:631"});
  CHECK(r.book.next_question(two, r.now) <= r.now + time::milliseconds(120));
  over_six("Laser", "laser.local", fe80_7);
  r.hear(one, message().ptr(instance("Laser"), 0), link(1));
  r.now = r.now + time::seconds(1);
  CHECK(r.news() == lines{"changed Laser [fe80::7%2]:631"});
}

TEST_CASE("book: a place that nobody takes at once is offered to who was left out") {
  reader r("_ipp._tcp", 1);
  const auto one = r.open(link(1)), two = r.open(link(2));
  (void)r.run(two, time::minutes(20)); // the next question for the type is minutes away
  // Whether the link is asked for the type in the next 1.2 s.
  const auto asked = [&] {
    int times = 0;
    std::byte room[1472];
    for (const time::instant end = r.now + time::milliseconds(1200);;) {
      const time::instant due = r.book.next_question(two, r.now);
      if (due > end)
        return times;
      r.now = due;
      while (const std::size_t size = r.book.write_question(two, room, r.now).size) {
        bool ok = false;
        times += mdns::testing::read(std::span(room).first(size), ok)
                     .count(mdns::testing::named("_ipp._tcp.local"), dns::type_ptr);
      }
    }
  };
  const auto first = [] { return printer("First", "first.local", on_link(1, 9)); };
  r.hear(one, first(), link(1));
  CHECK(r.news() == lines{"found First 10.0.1.9:631"});
  r.hear(two, printer("Silent", "silent.local", on_link(2, 8)), link(2), false, 8);
  r.hear(two, printer("Laser", "laser.local", on_link(2, 9)), link(2)); // finds no place there
  CHECK(r.run(two, time::seconds(60)).empty());
  r.hear(one, first(), link(1));
  CHECK(r.run(two, time::seconds(65)).empty()); // nobody knows where "Silent" is any more
  CHECK_EQ(asked(), 0);
  r.hear(one, message().ptr(instance("First"), 0), link(1));
  r.now = r.now + time::seconds(1);
  CHECK(r.news() == lines{"gone First 10.0.1.9:631"});
  CHECK(asked() >= 1);
  r.hear(two, printer("Laser", "laser.local", on_link(2, 9)), link(2));
  CHECK(r.news() == lines{"found Laser 10.0.2.9:631"});
}

TEST_CASE("book: who follows another of its name keeps its place while there is no memory for it") {
  for (const int refused : {0, 1}) {
    reader r("_ipp._tcp", 1);
    const auto one = r.open(link(1)), two = r.open(link(2));
    r.hear(one, printer("Hall", "a.local", on_link(1, 9)), link(1));
    CHECK(r.news() == lines{"found Hall 10.0.1.9:631"});
    r.hear(two, message().ptr(instance("Half")), link(2), false, 8); // the table's one place
    r.hear(two, printer("Hall", "c.local", on_link(2, 9)), link(2)); // beside it, being known
    CHECK(r.news().empty());
    r.hear(one, message().ptr(instance("Hall"), 0), link(1));
    r.now = r.now + time::seconds(1);
    r.refuse = refused;
    lines told = r.news();
    CHECK_EQ(r.refuse, 0);            // it was asked for in that look
    r.now = r.now + time::seconds(1); // nobody says anything more
    for (std::string& line : r.news())
      told.push_back(std::move(line));
    CHECK(told == (lines{"gone Hall 10.0.1.9:631", "found Hall 10.0.2.9:631"}));
  }
}

TEST_CASE("book: an address that is near once this computer has another is taken at once") {
  reader r;
  net::link_info six = link(1, true);
  six.ipv4 = {};
  const auto far = io::ipv6_address::from_groups(0x2001, 0xdb8, 1, 0, 0, 0, 0, 9);
  const auto near = io::ipv6_address::from_groups(0x2001, 0xdb8, 2, 0, 0, 0, 0, 9);
  const auto at = r.open(six);
  const auto name = instance("Laser");
  r.hear(at,
         message()
             .ptr(name)
             .srv(name, "laser.local", 631)
             .txt(name, no_text)
             .aaaa("laser.local", far)
             .aaaa("laser.local", near),
         six, true);
  CHECK(r.news().empty()); // a better one may come
  CHECK(r.settled() == lines{"found Laser [2001:db8:1::9]:631"});
  six.ipv6[1] = io::ipv6_address::from_groups(0x2001, 0xdb8, 2, 0, 0, 0, 0, 1);
  six.ipv6_prefix[1] = 64;
  six.ipv6_count = 2;
  r.book.update(at, six, r.now);
  CHECK(r.news() == lines{"changed Laser [2001:db8:2::9]:631"});
}

TEST_CASE("book: in another network what is silent goes after ten seconds, and stays in the same") {
  for (const int change : {0, 1, 2}) {
    reader r;
    net::link_info here = link(1);
    const auto at = r.open(here);
    r.hear(at, printer("Laser", "laser.local", on_link(1, 9)), here);
    CHECK_EQ(r.news().size(), 1u);
    r.now = r.now + time::seconds(2);
    if (change == 0)
      here.ipv4_prefix = 16; // the same address
    else if (change == 1)
      here.ipv4 = on_link(5, 1);
    else
      ++here.returns;
    r.book.update(at, here, r.now);
    CHECK(r.news().empty());
    r.now = r.now + time::seconds(11);
    CHECK(r.news() == (change == 0 ? lines{} : lines{"gone Laser 10.0.1.9:631"}));
  }
}

TEST_CASE("book: a question that another asked by IPv4 is still asked by IPv6 (RFC 6762 20)") {
  reader r;
  const auto six = link(1, true);
  const auto at = r.open(six);
  r.hear(at, message(0).question(mdns::testing::named("_ipp._tcp.local"), dns::type_ptr), six);
  CHECK_EQ(r.book.stats().suppressed, 1u);
  r.hear(at, message(0).question(mdns::testing::named("_ipp._tcp.local"), dns::type_ptr), six,
         true);
  CHECK_EQ(r.book.stats().suppressed, 2u);
}

TEST_CASE("book: a text's entry whose key is none is there neither to read nor raw") {
  const auto text = net::service_text::keep(strings({"a\x01=1", "a?=2", "b"}));
  REQUIRE(text);
  CHECK((*text)["a?"] == "2");
  CHECK(text->raw("a?") == "2");
  int entries = 0;
  text->each([&](const mdns::text_entry&) { ++entries; });
  CHECK_EQ(entries, 2);
}

TEST_CASE("book: messages in any order leave what a book has that hears them at once") {
  // Names, hosts, addresses and types of a small world, said by its links in a random order; at the
  // end everybody says all again. The list is that of who heard only the end.
  std::uint32_t luck = 7;
  const auto pick = [&](std::uint32_t below) {
    luck = luck * 1103515245u + 12345u;
    return (luck >> 16) % below;
  };
  const char* const labels[] = {"Laser", "Ink"};
  const char* const hosts[] = {"a.local", "b.local", "c.local"};
  const char* const types[] = {"_ipp._tcp.local", "_ipps._tcp.local"};
  std::size_t most_there = 0;
  for (int round = 0; round < 200; ++round) {
    const net::service_kind kind{{"_ipp._tcp", "_ipps._tcp"}};
    reader r(kind), fresh(kind);
    std::array<std::size_t, 2> at{}, fresh_at{};
    for (unsigned n : {0u, 1u}) {
      at[n] = r.open(link(n + 1));
      fresh_at[n] = fresh.open(link(n + 1));
    }
    int told = 0;
    const auto look = [&] {
      r.work();
      while (const auto news = r.book.take_news(true)) {
        told += news->what == net::service_change::found  ? 1
                : news->what == net::service_change::gone ? -1
                                                          : 0;
        REQUIRE(told >= 0);
      }
      REQUIRE(static_cast<std::size_t>(told) == r.there());
      REQUIRE(r.book.next_news(r.now) > r.now);
    };
    struct offer {
      std::uint32_t host = 0;
      bool there = false;
    };
    offer offers[2][2][2]{};
    const auto say = [&](unsigned n, unsigned label, unsigned type, bool again) {
      const offer& one = offers[n][label][type];
      const auto name = instance(labels[label], types[type]);
      message m;
      if (one.there) {
        const auto last = static_cast<std::uint8_t>(10 + one.host % 2); // two hosts share one
        m.ptr(name, 4500, types[type])
            .srv(name, hosts[one.host], static_cast<std::uint16_t>(631 + type))
            .txt(name, no_text)
            .a(hosts[one.host], on_link(n + 1, last));
      } else {
        m.ptr(name, 0, types[type]);
      }
      r.hear(at[n], m, link(n + 1));
      if (again && one.there)
        fresh.hear(fresh_at[n], m, link(n + 1));
    };
    for (int step = 0; step < 30; ++step) {
      const unsigned n = pick(2), label = pick(2), type = pick(2);
      offers[n][label][type] = {pick(3), pick(3) != 0};
      say(n, label, type, false);
      r.now = r.now + time::milliseconds(200 + 400 * pick(5));
      if (pick(3) == 0)
        look();
    }
    r.now = r.now + time::seconds(3);
    for (unsigned n : {0u, 1u})
      for (unsigned label : {0u, 1u})
        for (unsigned type : {0u, 1u})
          say(n, label, type, true);
    r.now = r.now + time::seconds(3); // what was replaced has ended
    fresh.now = r.now;
    look();
    fresh.work();
    REQUIRE(r.there() == fresh.there());
    most_there = std::max(most_there, r.there());
  }
  CHECK(most_there >= 4);
}

TEST_CASE("service: a web address for each family and type, and a path that is none is refused") {
  net::service one;
  std::memcpy(one.type, "_http._tcp", 11);
  const io::ipv4_address four = on_link(1, 9);
  one.address = {{io::ipv6_address::mapped(four), 8080}, 1};
  CHECK_EQ(std::string(one.url("/status")), std::string("http://10.0.1.9:8080/status"));
  CHECK_EQ(std::string(one.url().c_str()), std::string("http://10.0.1.9:8080/"));
  std::memcpy(one.type, "_https._tcp", 12);
  CHECK_EQ(std::string(one.url()), std::string("https://10.0.1.9:8080/"));
  std::memcpy(one.type, "_ipps._tcp", 11);
  one.address = {{fe80_7, 631}, 2};
  CHECK_EQ(std::string(one.url()), std::string("https://[fe80::7]:631/")); // no room for the link
  const std::string longest = "/" + std::string(net::service_url::max_path - 1, 'a');
  CHECK(std::string(one.url(longest)).ends_with(longest));
  const auto refuses = [&](const std::string& path, vtr::errc why) {
    try {
      (void)one.url(path);
    } catch (const invalid_argument& e) {
      return e.is(why);
    }
    return false;
  };
  CHECK(refuses(longest + "a", errc::message_too_long));
  CHECK(refuses("status", errc::invalid_argument));
  CHECK(refuses("", errc::invalid_argument));
}
