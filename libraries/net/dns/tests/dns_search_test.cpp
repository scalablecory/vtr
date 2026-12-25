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
  made.set(suffixes);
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

TEST_CASE("resolv.conf: the last ndots counts, 15 at most, and what is no number is not one") {
  CHECK_EQ(dns::parse_ndots("search a.example\n"), 1u);
  CHECK_EQ(dns::parse_ndots("options ndots:5\n"), 5u);
  CHECK_EQ(dns::parse_ndots("options edns0 ndots:0 trust-ad"), 0u);
  CHECK_EQ(dns::parse_ndots("options ndots:2 ndots:3\noptions rotate\n"), 3u);
  CHECK_EQ(dns::parse_ndots("options ndots:14"), 14u);
  CHECK_EQ(dns::parse_ndots("options ndots:16"), 15u);
  CHECK_EQ(dns::parse_ndots("options ndots:42949672970"), 15u);
  for (const char* none : {"options ndots:", "options ndots:x", "options ndots:-1", "ndots:5",
                           "options # ndots:5", "options xndots:5"})
    CHECK_EQ(dns::parse_ndots(none), 1u);
}

TEST_CASE("dns search list: a name with a dot anywhere is whole") {
  const dns::search_list list;
  CHECK(list.order("printer") == dns::search_order::list_first);
  for (const char* whole : {"printer.", "www.example", ".", ""})
    CHECK(list.order(whole) == dns::search_order::as_written);
}

TEST_CASE("dns search list: with ndots a name with fewer dots is short, and with none a bare one "
          "is asked for as it is first") {
  dns::search_list list;
  const std::array<std::string_view, 1> one{"a"};
  list.set(one, 2);
  CHECK(list.order("db") == dns::search_order::list_first);
  CHECK(list.order("db.shop") == dns::search_order::list_first);
  CHECK(list.order("db.shop.svc") == dns::search_order::as_written);
  CHECK(list.order("db.") == dns::search_order::as_written);
  list.set(one, 0);
  CHECK(list.order("db") == dns::search_order::written_first);
  CHECK(list.order("db.shop") == dns::search_order::as_written);
  CHECK(list.complete("db", 1).c_str() == nullptr); // there is no second suffix
}

TEST_CASE(
    "dns search list: it has the domain of a name under one of its suffixes, by whole labels") {
  const auto list = list_of({"office.example", "Cluster.local.", "corp.local"});
  for (const char* in : {"db.shop.svc.cluster.local", "db.cluster.local", "DB.CLUSTER.LOCAL",
                         "db.cluster.local.", "x.corp.local"})
    CHECK(list.has_domain_of(in));
  for (const char* out : {"evilcluster.local", "db.evilcluster.local", "grinder.local",
                          "cluster.local", "cluster.local.", "corp.local", "local", "local.",
                          ".cluster.local.example", "cluster.local.grinder.local", "", "."})
    CHECK(!list.has_domain_of(out));
  CHECK(!list_of({}).has_domain_of("db.cluster.local"));
}

TEST_CASE("dns search list: the suffix `local` has the domain of no name") {
  const auto list = list_of({"local", "LOCAL.", "corp.local"});
  CHECK(!list.has_domain_of("grinder.local"));
  CHECK(!list.has_domain_of("db.cluster.local"));
  CHECK(list.has_domain_of("db.corp.local"));
}

TEST_CASE("dns search list: the suffix `local` completes no name with a dot (RFC 6762 21)") {
  const auto list = list_of({"LOCAL.", "corp.local"});
  CHECK(list.complete("www.example.com", 0).c_str() == nullptr);
  CHECK(list.complete("www.corp", 0).c_str() == nullptr); // though corp.local is listed too
  CHECK_EQ(list.complete("printer", 0).view(), "printer.LOCAL");
  CHECK_EQ(list.complete("db.shop", 1).view(), "db.shop.corp.local");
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
