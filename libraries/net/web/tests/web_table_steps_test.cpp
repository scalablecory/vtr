// The way to each route as testing/table_steps.hpp reads it from the compiler's tree.
#include <string>
#include <vector>
#include <vtr/testing/testing.hpp>
#include <vtr/web/testing/match_cases.hpp>
#include <vtr/web/testing/table_steps.hpp>

namespace web = vtr::web;
namespace steps = vtr::web::testing;

namespace {

// Two routes of one length and one of another; two texts of one length with a capture and a
// catch-all after them.
using mixed =
    web::routes<web::get<"/ab", steps::any<>>, web::get<"/cd", steps::any<>>,
                web::get<"/longer", steps::any<>>, web::put<"/n/{id}/x", steps::any<steps::u32>>,
                web::get<"/f/{path...}", steps::any<steps::sv>>>;

// A section as "length,at_least;characters looked at;text;capture".
std::string line(const steps::route_steps& way) {
  std::string out = std::to_string(way.route) + " " + std::string(way.method);
  for (const steps::path_section& section : way.sections) {
    out += " " + std::to_string(section.length) + "," + std::to_string(section.at_least) + ";";
    for (const std::size_t at : section.looked_at)
      out += std::to_string(at) + ",";
    out += ";" + section.text + ";" + std::string(section.capture);
  }
  return out;
}

} // namespace

TEST_CASE("the way to each route has its length, the characters looked at, texts and captures") {
  const std::vector<steps::route_steps> ways = steps::steps_of_routes<mixed>();
  REQUIRE(ways.size() == 5);
  CHECK_EQ(line(ways[0]), "0 GET 3,0;1,;/ab;");
  CHECK_EQ(line(ways[1]), "1 GET 3,0;1,;/cd;");
  CHECK_EQ(line(ways[2]), "2 GET 7,0;;/longer;");
  CHECK_EQ(line(ways[3]), "3 PUT 0,3;1,;/n/;digits 0,0;;/x;");
  CHECK_EQ(line(ways[4]), "4 GET 0,3;1,;/f/;rest");
}

TEST_CASE("a way has every character looked at in a section, in order") {
  using pairs = web::routes<web::get<"/k/aa", steps::any<>>, web::get<"/k/ab", steps::any<>>,
                            web::get<"/k/ba", steps::any<>>, web::get<"/k/bb", steps::any<>>>;
  const std::vector<steps::route_steps> ways = steps::steps_of_routes<pairs>();
  REQUIRE(ways.size() == 4);
  // No switch asks for the length, which is the same for all.
  CHECK_EQ(line(ways[0]), "0 GET 0,5;3,4,;/k/aa;");
  CHECK_EQ(line(ways[3]), "3 GET 0,5;3,4,;/k/bb;");
}

TEST_CASE("after a capture the length and the characters are counted from its end") {
  using after = web::routes<web::get<"/u/{v}/aa", steps::any<steps::sv>>,
                            web::get<"/u/{v}/ab", steps::any<steps::sv>>,
                            web::get<"/u/{v}/longer", steps::any<steps::sv>>>;
  const std::vector<steps::route_steps> ways = steps::steps_of_routes<after>();
  REQUIRE(ways.size() == 3);
  CHECK_EQ(line(ways[0]), "0 GET 0,3;;/u/;text 3,0;2,;/aa;");
  CHECK_EQ(line(ways[1]), "1 GET 0,3;;/u/;text 3,0;2,;/ab;");
  CHECK_EQ(line(ways[2]), "2 GET 0,3;;/u/;text 7,0;;/longer;");
}

TEST_CASE("behind a text that routes share, characters are counted from the section's first") {
  using shared = web::routes<web::get<"/a/{x}", steps::any<steps::sv>>,
                             web::get<"/a/b/{y}", steps::any<steps::sv>>,
                             web::get<"/a/c/{y}", steps::any<steps::sv>>>;
  const std::vector<steps::route_steps> ways = steps::steps_of_routes<shared>();
  REQUIRE(ways.size() == 3);
  CHECK_EQ(line(ways[0]), "1 GET 0,5;3,;/a/b/;text 0,0;;;");
  CHECK_EQ(line(ways[1]), "2 GET 0,5;3,;/a/c/;text 0,0;;;");
  CHECK_EQ(line(ways[2]), "0 GET 0,3;;/a/;text 0,0;;;");
}
