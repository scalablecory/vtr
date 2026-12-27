// What a service_browser knows (detail/service_book.hpp), without a network: time is a number here,
// and the test writes what the neighbors say. And service.hpp: texts and web addresses.
#include <vtr/neighbors/detail/service_book.hpp>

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
  // It comes from 10.0.0.x of the link, or from fe80::x.
  void hear(std::size_t at, message what, const net::link_info& from, bool six = false) {
    const auto view = what.bytes();
    const auto copy = std::make_unique<std::byte[]>(view.size()); // of that size, for ASan
    std::memcpy(copy.get(), view.data(), view.size());
    book.heard(at, {copy.get(), view.size()},
               six ? fe80_7 : io::ipv6_address::mapped(on_link(from.number, 7)), now);
  }
  lines news(bool all = false) {
    lines out;
    while (const auto one = book.take_news(now, all)) {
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
  std::size_t there() {
    std::size_t count = 0;
    book.each(now, [&](const net::service&) { ++count; });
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
  r.hear(two, printer("Laser", "attic.local", on_link(2, 8)), link(2));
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
  r.book.each(r.now, [&](const net::service& one) { kept = one; });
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
  r.book.each(r.now, [&](const net::service& one) { CHECK(one.text["ty"] == "Model 6"); });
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
    CHECK_EQ(r.there(), 1u);
    if (nth == 1)
      left = r.blocks;
    CHECK_EQ(r.blocks, left);
  }
}

TEST_CASE("service: a web address for each family and type, and a path that is none is refused") {
  net::service one;
  std::memcpy(one.type, "_http._tcp", 11);
  const io::ipv4_address four = on_link(1, 9);
  one.address = {{io::ipv6_address::mapped(four), 8080}, 1};
  CHECK_EQ(std::string(one.url("/status")), std::string("http://10.0.1.9:8080/status"));
  CHECK_EQ(std::string(one.url().c_str()), std::string("http://10.0.1.9:8080/"));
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
