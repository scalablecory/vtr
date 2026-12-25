// The names that no server is asked for (vtr/dns/hosts.hpp): a hosts file's text, localhost,
// .local, .invalid and .onion.
#include <cstddef>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <vtr/dns/hosts.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using dns::family;

namespace {

std::string in_words(const dns::result& found) {
  std::string out(dns::describe(found.code));
  if (found.code == dns::status::ok)
    out.clear();
  for (std::size_t i = 0; i < found.count; ++i) {
    if (i != 0)
      out += " ";
    out +=
        found.type == dns::type_a ? io::text(found.v4(i)).c_str() : io::text(found.v6(i)).c_str();
  }
  return out;
}

// The text is read as a heap block of exactly its size: ASan sees a read past it.
std::string hosts(std::string_view text, std::string_view name, family kind = family::ipv4) {
  const std::unique_ptr<char[]> exact(new char[text.size()]);
  std::memcpy(exact.get(), text.data(), text.size());
  return in_words(dns::find_in_hosts({exact.get(), text.size()}, name, kind));
}

constexpr std::string_view absent = "there is no such name";
constexpr std::string_view other_family = "it has no address of this kind";

std::string here(std::string_view name, family kind = family::ipv4, std::string_view text = "") {
  const auto known = dns::known_here(name, kind, text, time::instant{});
  return known ? in_words(*known) : "ask a server";
}

} // namespace

TEST_CASE("dns hosts: each name of a line has its address, whatever stands between them") {
  constexpr std::string_view text = " 192.0.2.20 \t printer.office\tprinter\r\n10.0.0.1 router";
  CHECK_EQ(hosts(text, "printer.office"), "192.0.2.20");
  CHECK_EQ(hosts(text, "printer"), "192.0.2.20");
  CHECK_EQ(hosts(text, "router"), "10.0.0.1"); // the last line, with no end
  CHECK_EQ(hosts(text, "office"), absent);
  CHECK_EQ(hosts(text, "printe"), absent);
  CHECK_EQ(hosts(text, "192.0.2.20"), absent); // the address is no name
  CHECK_EQ(hosts("", "printer"), absent);
  CHECK_EQ(hosts("10.0.0.1", "printer"), absent);
}

TEST_CASE("dns hosts: capitals and the dot at the end of a full name make no difference") {
  CHECK_EQ(hosts("192.0.2.20 Printer.Office", "pRINTER.oFFICE"), "192.0.2.20");
  CHECK_EQ(hosts("192.0.2.20 printer.office", "printer.office."), "192.0.2.20");
  CHECK_EQ(hosts("192.0.2.20 printer.office.", "printer.office"), "192.0.2.20");
  CHECK_EQ(hosts("192.0.2.20 [a", "{A"), absent); // beside the letters
  CHECK_EQ(hosts("192.0.2.20 .", ""), absent);
  CHECK_EQ(hosts("192.0.2.20 .", "."), absent);
}

TEST_CASE("dns hosts: a comment begins anywhere and ends with its line") {
  constexpr std::string_view text = "# 192.0.2.1 a\n192.0.2.2 a # b\n192.0.2.3 c#d\n192.0.2.4#e";
  CHECK_EQ(hosts(text, "a"), "192.0.2.2");
  CHECK_EQ(hosts(text, "b"), absent);
  CHECK_EQ(hosts(text, "c"), "192.0.2.3");
  CHECK_EQ(hosts(text, "d"), absent);
  CHECK_EQ(hosts(text, "e"), absent);
}

TEST_CASE("dns hosts: several lines of a name add up in their order, once each, four at most") {
  constexpr std::string_view text = "10.0.0.1 a\n10.0.0.2 a a\n10.0.0.1 a\n10.0.0.3 a\n"
                                    "10.0.0.4 a\n10.0.0.5 a\n";
  CHECK_EQ(hosts(text, "a"), "10.0.0.1 10.0.0.2 10.0.0.3 10.0.0.4");
}

TEST_CASE("dns hosts: a name with addresses of the other family alone is there, without one of "
          "this") {
  constexpr std::string_view text = "10.0.0.1 four both\n2001:db8::1 six both\n";
  CHECK_EQ(hosts(text, "four", family::ipv6), other_family);
  CHECK_EQ(hosts(text, "six", family::ipv4), other_family);
  CHECK_EQ(hosts(text, "both", family::ipv4), "10.0.0.1");
  CHECK_EQ(hosts(text, "both", family::ipv6), "2001:db8::1");
}

TEST_CASE("dns hosts: a line that does not begin with an address is skipped, with what it names") {
  constexpr std::string_view text = "300.1.1.1 a\nrouter a\nfe80::1%eth0 a\n10.0.0.300 a b\n";
  CHECK_EQ(hosts(text, "a", family::ipv4), absent);
  CHECK_EQ(hosts(text, "a", family::ipv6), absent);
}

TEST_CASE("dns hosts: localhost and what is under it are this machine, whatever the file says") {
  for (const char* name : {"localhost", "LocalHost.", "app.localhost"}) {
    CHECK_EQ(here(name, family::ipv4, "10.0.0.9 localhost app.localhost"), "127.0.0.1");
    CHECK_EQ(here(name, family::ipv6), "::1");
  }
  CHECK_EQ(here("notlocalhost"), "ask a server");
  CHECK_EQ(here("localhost.example"), "ask a server");
}

TEST_CASE("dns hosts: a name under .local is refused, but for one in the hosts file") {
  const std::string refused = dns::describe(dns::status::local_name);
  CHECK_EQ(here("grinder.local"), refused);
  CHECK_EQ(here("Grinder.LOCAL.", family::ipv6), refused);
  CHECK_EQ(here("local"), refused);
  CHECK_EQ(here("glocal"), "ask a server");
  CHECK_EQ(here("grinder.local.example"), "ask a server");
  CHECK_EQ(here("grinder.local", family::ipv4, "10.0.0.7 grinder.local"), "10.0.0.7");
  CHECK_EQ(here("grinder.local", family::ipv6, "10.0.0.7 grinder.local"), other_family);
}

TEST_CASE("dns hosts: names under .invalid and .onion do not exist, and no server hears of them") {
  CHECK_EQ(here("a.invalid"), absent);
  CHECK_EQ(here("a.onion"), absent);
  CHECK_EQ(here("onion.example"), "ask a server");
  CHECK_EQ(here("a.onion", family::ipv4, "10.0.0.8 a.onion"), "10.0.0.8");
}

TEST_CASE("dns hosts: an address as text and what is no name are the resolver's to answer") {
  CHECK_EQ(here("192.0.2.1", family::ipv4, "10.0.0.1 192.0.2.1"), "ask a server");
  CHECK_EQ(here("::1", family::ipv6, "::2 ::1"), "ask a server");
  CHECK_EQ(here(""), "ask a server");
  CHECK_EQ(here("a..localhost"), "ask a server");
  CHECK_EQ(here(std::string_view("a\0.localhost", 12)), "ask a server");
  CHECK_EQ(here(std::string(300, 'a') + ".local"), "ask a server");
}

TEST_CASE("dns hosts: an answer that no server gave says so, and is good for a minute") {
  const time::instant now{5'000'000'000};
  const auto known = dns::known_here("printer", family::ipv4, "192.0.2.20 printer", now);
  REQUIRE(known);
  CHECK(known->from_cache);
  CHECK_EQ((known->expires - now).ns, 60'000'000'000);
  CHECK_EQ(known->type, dns::type_a);
}
