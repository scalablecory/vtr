// The negotiation reference web_accept_fuzz compares the router against
// (fuzz/accept_reference.hpp): its ratings by hand, from RFC 9110 12.4.2 and 12.5.1 and the
// rules negotiate.hpp states, and against web::match_accept and web::match_accepts on the
// same inputs.
#include <iterator>
#include <random>
#include <span>
#include <string>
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

TEST_CASE("accept reference: it agrees with web::match_accepts on random values") {
  // Values built from the pieces an Accept parser trips on: types, weights good and bad,
  // quotes, backslashes, OWS, commas, semicolons, case. A fixed seed: the same values
  // every run.
  static constexpr std::string_view pieces[] = {"text", "/",  "html", "application", "json",
                                                "*",    ",",  ";",    "q=",          "0.5",
                                                "1",    "q",  "=",    " ",           "\t",
                                                "\"",   "\\", "a=b",  "Q=0.25",      "TEXT",
                                                "Json", "x",  "",     "0.",          "1.000"};
  static constexpr std::string_view types[] = {"application/json", "text/html", "text/plain"};
  std::mt19937 random(1);
  int differ = 0;
  for (int n = 0; n < 20000; ++n) {
    std::string accept;
    const std::size_t length = random() % 12;
    for (std::size_t i = 0; i < length; ++i)
      accept += pieces[random() % std::size(pieces)];
    vtr::web::accept_match got[3];
    vtr::web::match_accepts(accept, types, got);
    for (int k = 0; k < 3; ++k) {
      const web_fuzz::rating want = web_fuzz::rate({accept}, types[k]);
      const vtr::web::accept_match one = vtr::web::match_accept(accept, types[k]);
      if (got[k].specificity != want.specificity || got[k].value != want.weight ||
          one.specificity != got[k].specificity || one.value != got[k].value) {
        if (++differ <= 3) // the first few, whole
          CHECK_EQ(accept + " as " + std::string(types[k]), std::string("agreeing"));
      }
    }
  }
  CHECK_EQ(differ, 0);
}

TEST_CASE("accept reference: match_accepts replaces only a less specific rating, and "
          "leaves those past its types alone") {
  static constexpr std::string_view types[] = {"text/html", "text/plain", "image/png"};
  // Ratings from an earlier field: text/html by "text/*", text/plain by itself; the third
  // is the caller's, past the two types given first.
  vtr::web::accept_match out[3] = {{2, 100}, {3, 200}, {0, 0}};
  const std::span<const std::string_view> two(types, 2);
  vtr::web::match_accepts("text/html;q=0.5, text/plain;q=0.9, */*;q=0.4", two, out);
  CHECK_EQ(int{out[0].specificity}, 3); // more specific: replaced
  CHECK_EQ(int{out[0].value}, 500);
  CHECK_EQ(int{out[1].specificity}, 3); // as specific: the first kept
  CHECK_EQ(int{out[1].value}, 200);
  CHECK_EQ(int{out[2].specificity}, 0); // past the types given: alone, though "*/*" rates it
  CHECK_EQ(int{out[2].value}, 0);
  const std::span<vtr::web::accept_match> first(out, 1); // fewer ratings than types
  vtr::web::match_accepts("text/plain, image/png", types, first);
  CHECK_EQ(int{out[1].value}, 200);
  CHECK_EQ(int{out[2].value}, 0);
}
