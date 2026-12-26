// A table of 200 routes in the shapes of a real API, one prefix with two captures over most
// of them. That this file compiles is a test too: Clang, with its default limit of steps for
// a constant expression, builds the table's tree and checks its overlaps.
#include <array>
#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vtr/testing/testing.hpp>
#include <vtr/web/testing/match_cases.hpp>

namespace web = vtr::web;
using web::testing::any;
using web::testing::match;
using web::testing::sv;
using web::testing::u32;

namespace {

inline constexpr std::size_t resources = 20;

// The name of resource I: two letters of its own, then 2 to 10 that many share.
template <std::size_t I>
inline constexpr auto resource = [] {
  web::fixed_string<5 + I % 9> out{};
  for (std::size_t i = 0; i < 4 + I % 9; ++i)
    out.text[i] = "xxsources-of"[i];
  out.text[0] = static_cast<char>('a' + I);
  out.text[1] = static_cast<char>('a' + I % 5);
  return out;
}();

template <web::fixed_string Before, std::size_t I, web::fixed_string After>
consteval auto path() {
  constexpr std::size_t before = Before.length(), name = resource<I>.length();
  web::fixed_string<before + name + After.length() + 1> out{};
  std::size_t at = 0;
  for (const sv part : {Before.view(), resource<I>.view(), After.view()})
    for (const char c : part)
      out.text[at++] = c;
  return out;
}

template <std::size_t I>
struct shapes {
  template <web::fixed_string After>
  static constexpr auto repo = path<"/repos/{owner}/{repo}/", I, After>();
  template <class... Before>
  using after = web::routes<
      Before..., web::get<repo<"">, any<sv, sv>>, web::post<repo<"">, any<sv, sv>>,
      web::get<repo<"/{id}">, any<sv, sv, u32>>, web::patch<repo<"/{id}">, any<sv, sv, u32>>,
      web::delete_<repo<"/{id}">, any<sv, sv, u32>>,
      web::get<repo<"/{id}/comments">, any<sv, sv, u32>>, web::get<path<"/", I, "">(), any<>>,
      web::get<path<"/orgs/{org}/", I, "">(), any<sv>>,
      web::get<path<"/orgs/{org}/", I, "/{id}">(), any<sv, u32>>,
      web::get<path<"/users/{name}/", I, "">(), any<sv>>>;
};
inline constexpr int per_resource = 10;

template <std::size_t I, class Routes>
struct add;
template <std::size_t I, class... R>
struct add<I, web::routes<R...>> {
  using next = typename shapes<I>::template after<R...>;
  using type = typename add<I + 1, next>::type;
};
template <class... R>
struct add<resources, web::routes<R...>> {
  using type = web::routes<R...>;
};
// A class of its own, not an alias: the alias's name, every route in it, would be part of the
// name of each of the matcher's functions, and most of the time this file takes to compile.
struct large : add<1, shapes<0>::after<>>::type {};

template <std::size_t I>
void check_resource() {
  const std::string name(resource<I>.view());
  const std::string repo = "/repos/ada/engine/" + name;
  const auto at = [](int shape) { return static_cast<int>(I) * per_resource + shape; };
  CHECK_EQ(match<large>("GET", repo).route, at(0));
  CHECK_EQ(match<large>("POST", repo).route, at(1));
  CHECK_EQ(match<large>("GET", repo + "/17").route, at(2));
  CHECK_EQ(match<large>("PATCH", repo + "/17").route, at(3));
  CHECK_EQ(match<large>("DELETE", repo + "/17").route, at(4));
  const std::string comments = repo + "/17/comments";
  const auto got = match<large>("GET", comments);
  CHECK_EQ(got.route, at(5));
  CHECK_EQ(got.captures[0], sv("ada"));
  CHECK_EQ(got.captures[1], sv("engine"));
  CHECK_EQ(got.captures[2], sv("17"));
  CHECK_EQ(match<large>("GET", "/" + name).route, at(6));
  CHECK_EQ(match<large>("GET", "/orgs/a/" + name).route, at(7));
  CHECK_EQ(match<large>("GET", "/orgs/a/" + name + "/1").route, at(8));
  CHECK_EQ(match<large>("GET", "/users/a/" + name).route, at(9));
  CHECK_EQ(match<large>("GET", repo + "x").route, -1);
  CHECK_EQ(match<large>("GET", repo + "/17/comment").route, -1);
  CHECK_EQ(match<large>("GET", "/%72epos/ada/engine/" + name).route, at(0));
}

} // namespace

TEST_CASE("web: a table of 200 routes compiles, and each takes its path") {
  CHECK_EQ(web::route_count<large>, 200u);
  []<std::size_t... I>(std::index_sequence<I...>) {
    (check_resource<I>(), ...);
  }(std::make_index_sequence<resources>{});
}
