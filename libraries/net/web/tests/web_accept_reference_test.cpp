// The negotiation reference web_accept_fuzz compares the router against
// (fuzz/accept_reference.hpp): its ratings by hand, from RFC 9110 12.4.2 and 12.5.1 and the
// rules negotiate.hpp states, and against web::match_accept on the same inputs.
#include <string_view>
#include <vector>
#include <vtr/testing/testing.hpp>
#include <vtr/web/negotiate.hpp>

#include "../fuzz/accept_reference.hpp"

using std::string_view_literals::operator""sv;

namespace {

int weight(std::string_view accept, std::string_view type) {
  return web_fuzz::rate({accept}, type).weight;
}
int specificity(std::string_view accept, std::string_view type) {
  return web_fuzz::rate({accept}, type).specificity;
}

} // namespace

TEST_CASE("accept reference: the most specific range rates a type, the first among equals") {
  CHECK_EQ(weight("text/*;q=0.3, text/html;q=0.7, */*;q=0.1", "text/html"), 700);
  CHECK_EQ(specificity("text/*;q=0.3, text/html;q=0.7, */*;q=0.1", "text/html"), 3);
  CHECK_EQ(weight("text/*;q=0.3, */*;q=0.1", "text/plain"), 300);
  CHECK_EQ(weight("*/*;q=0.1", "image/png"), 100);
  CHECK_EQ(specificity("*/*;q=0.1", "image/png"), 1);
  CHECK_EQ(weight("text/html;q=0.2, text/html;q=0.9", "text/html"), 200);
  CHECK_EQ(weight("image/png", "text/html"), 0);
  CHECK_EQ(specificity("image/png", "text/html"), 0);
  CHECK_EQ(weight("TEXT/Html", "text/html"), 1000);
}

TEST_CASE("accept reference: qvalues have up to three decimals, 1 only with zeros") {
  CHECK_EQ(weight("a/b;q=0", "a/b"), 0);
  CHECK_EQ(weight("a/b;q=0.", "a/b"), 0);
  CHECK_EQ(weight("a/b;q=0.5", "a/b"), 500);
  CHECK_EQ(weight("a/b;q=0.05", "a/b"), 50);
  CHECK_EQ(weight("a/b;q=0.125", "a/b"), 125);
  CHECK_EQ(weight("a/b;Q=1.000", "a/b"), 1000);
  CHECK_EQ(specificity("a/b;q=0.1234", "a/b"), 0); // four decimals: dropped
  CHECK_EQ(specificity("a/b;q=1.001", "a/b"), 0);
  CHECK_EQ(specificity("a/b;q=2", "a/b"), 0);
  CHECK_EQ(specificity("a/b;q=", "a/b"), 0);
  CHECK_EQ(specificity("a/b;q", "a/b"), 0);
  CHECK_EQ(specificity("a/b;q=.5", "a/b"), 0);
}

TEST_CASE("accept reference: a parameter before the weight matches nothing, after it nothing") {
  CHECK_EQ(specificity("text/html;level=1", "text/html"), 0);
  CHECK_EQ(specificity("text/html;level=1;q=0.5", "text/html"), 0);
  CHECK_EQ(weight("text/html;q=0.5;level=1", "text/html"), 500);
  CHECK_EQ(weight("text/html ; ; q=0.5", "text/html"), 500); // OWS and an empty parameter
  CHECK_EQ(specificity("text/html;q =0.5", "text/html"), 0); // "q " is another name
}

TEST_CASE("accept reference: quoted strings hide commas and semicolons") {
  CHECK_EQ(weight("text/html;q=0.5;a=\"x,y;q=1\", text/plain;q=0.4", "text/plain"), 400);
  CHECK_EQ(weight("text/html;q=0.5;a=\"x\\\",text/plain\"", "text/plain"), 0);
  // An escaped quote does not end the string: ", text/plain, y" stays inside it.
  CHECK_EQ(weight("text/html;a=\"x\\\", text/plain, y\"", "text/plain"), 0);
  CHECK_EQ(specificity("a/b;c=\"d,e\";q=1, a/b;q=0.3", "a/b"), 3);
  CHECK_EQ(weight("a/b;c=\"d,e\";q=1, a/b;q=0.3", "a/b"), 300);
}

TEST_CASE("accept reference: an element that does not parse is skipped") {
  CHECK_EQ(weight("text, */json, /x, a/, a b/c, , text/html;q=0.6", "text/html"), 600);
  CHECK_EQ(specificity("*/json", "text/json"), 0);
}

TEST_CASE("accept reference: repeated fields are one list") {
  const std::vector<std::string_view> two = {"text/*;q=0.1", "text/html;q=0.9, */*"};
  CHECK_EQ(web_fuzz::rate(two, "text/html").weight, 900);
  CHECK_EQ(web_fuzz::rate(two, "text/plain").weight, 100);
  CHECK_EQ(web_fuzz::rate(two, "image/png").weight, 1000);
  CHECK_EQ(web_fuzz::rate({}, "text/html").specificity, 0);
}

TEST_CASE("accept reference: it agrees with web::match_accept") {
  constexpr std::string_view accepts[] = {"text/*;q=0.3, text/html;q=0.7, */*;q=0.1",
                                          "a/b;q=0.05",
                                          "a/b;q=1.001",
                                          "text/html;level=1;q=0.5",
                                          "text/html;q=0.5;level=1",
                                          "text/html;q=0.5;a=\"x,y;q=1\", text/plain;q=0.4",
                                          "text, */json, /x, a/, a b/c, , text/html;q=0.6",
                                          "TEXT/*;Q=0.250",
                                          "text/html;q=0.2, text/html;q=0.9, a/*;q=0.4, a/*",
                                          "text/html;a=\"x\\\", text/plain, y\""};
  constexpr std::string_view types[] = {"text/html", "text/plain", "a/b", "image/png"};
  for (const std::string_view accept : accepts)
    for (const std::string_view type : types) {
      const vtr::web::accept_match got = vtr::web::match_accept(accept, type);
      const web_fuzz::rating want = web_fuzz::rate({accept}, type);
      CHECK_EQ(int{got.specificity}, want.specificity);
      CHECK_EQ(int{got.value}, want.weight);
    }
}
