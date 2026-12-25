// The search line of a resolv.conf text, and the list of suffixes that completes a short name.
#include <array>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/dns/resolv_conf.hpp>
#include <vtr/dns/search_list.hpp>
#include <vtr/dns/searching_resolver.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;

namespace {

// The suffixes of `text`, which is read from a copy of exactly its size, with a comma behind each.
std::string suffixes_of(std::string_view text, std::size_t room = 6) {
  const std::unique_ptr<char[]> exact(new char[text.size()]);
  std::memcpy(exact.get(), text.data(), text.size());
  std::vector<std::string_view> out(room);
  const std::size_t count = dns::parse_search_line({exact.get(), text.size()}, out);
  std::string all;
  for (std::size_t i = 0; i < count; ++i)
    all += std::string(out[i]) + ",";
  return all;
}

dns::search_list list_of(std::initializer_list<std::string_view> suffixes) {
  dns::search_list made;
  made.set({suffixes.begin(), suffixes.size()});
  return made;
}

} // namespace

TEST_CASE("resolv.conf: the last search or domain line counts, whichever it is") {
  CHECK_EQ(suffixes_of("search a.example b.example\nnameserver 10.0.0.1\n"),
           "a.example,b.example,");
  CHECK_EQ(suffixes_of("search a.example\ndomain b.example"), "b.example,");
  CHECK_EQ(suffixes_of("domain b.example\n  search\tc.example  d.example\r\n"),
           "c.example,d.example,");
  CHECK_EQ(suffixes_of("nameserver 10.0.0.1\noptions ndots:5\n"), "");
}

TEST_CASE("resolv.conf: a search line's comments and keywords that only begin alike give nothing, "
          "and a dot at the end of a suffix is taken off") {
  CHECK_EQ(suffixes_of("#search a.example\n;domain b.example\nsearchx c.example\n"), "");
  CHECK_EQ(suffixes_of("search a.example. . b.example # c.example\n"), "a.example,b.example,");
  for (const char* nothing : {"search", "search ", "search # none"})
    CHECK_EQ(suffixes_of(std::string("search a.example\n") + nothing), "a.example,");
  CHECK_EQ(suffixes_of("search a.example\nsearch .\n"), "");
}

TEST_CASE("resolv.conf: suffixes past the room for them are dropped") {
  CHECK_EQ(suffixes_of("search a b c d", 2), "a,b,");
  CHECK_EQ(suffixes_of("search a b c d", 0), "");
}

TEST_CASE("dns search list: what is no domain's name, or is there already, is left out") {
  const auto list = list_of({"a.example", ".b.example", "", "A.Example.", "c..example", "d"});
  REQUIRE(list.size() == 2);
  CHECK_EQ(list[0], "a.example");
  CHECK_EQ(list[1], "d");
}

TEST_CASE("dns search list: it holds six, and a new list takes the place of the old one") {
  auto list = list_of({"a", "b", "c", "d", "e", "f", "g"});
  CHECK_EQ(list.size(), 6u);
  CHECK_EQ(list[5], "f");
  const std::array<std::string_view, 1> other{"z"};
  list.set(other);
  REQUIRE(list.size() == 1);
  CHECK_EQ(list[0], "z");
}

TEST_CASE("dns search list: a name with a dot anywhere is whole") {
  CHECK(dns::search_list::completes("printer"));
  for (const char* whole : {"printer.", "www.example", ".", ""})
    CHECK(!dns::search_list::completes(whole));
}

TEST_CASE("dns search list: a completed name is as long as a host's name may be, and no longer") {
  const std::string suffix(100, 's'); // no domain's name, so it is joined here by hand
  const std::string longest(153, 'n');
  const dns::host_text fits(longest, suffix);
  REQUIRE(fits.c_str() != nullptr);
  CHECK_EQ(fits.view(), longest + "." + suffix);
  CHECK(dns::host_text(longest + "n", suffix).c_str() == nullptr);
  CHECK(dns::host_text(longest + "n", suffix).view().empty());
  CHECK(dns::host_text("", suffix).c_str() == nullptr);
  CHECK(dns::host_text("printer", "").c_str() == nullptr);
  CHECK_EQ(list_of({"a", "b.example"}).complete("printer", 1).view(), "printer.b.example");
}

TEST_CASE("dns search list: it covers its suffixes and the names under them, by whole labels") {
  const auto list = list_of({"a", "corp.local"});
  for (const char* own : {"corp.local", "x.corp.local", "X.CORP.LOCAL.", "b.a"})
    CHECK(list.covers(own));
  for (const char* other : {"local", "xcorp.local", "x.local", ""})
    CHECK(!list.covers(other));
}

TEST_CASE("dns system_result: copied into a dns::result it loses the name alone") {
  dns::result found;
  found.code = dns::status::ok;
  found.count = 1;
  const dns::system_result named(found, dns::host_text("printer.office.example."));
  CHECK_EQ(named.full_name(), "printer.office.example");
  const dns::result plain = named;
  CHECK(plain.code == dns::status::ok);
  CHECK_EQ(plain.count, 1u);
  CHECK(dns::system_result().full_name().empty());
}
