// Bodies and results with containers, a body's own check(), and web::testing::ask
// (vtr/web/json.hpp, vtr/web/testing/ask.hpp; decision 0255 items 23 to 26).
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <new>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/json/json.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/predicates.hpp>
#include <vtr/web/testing/ask.hpp>

namespace json = vtr::json;
namespace web = vtr::web;
using std::string_view_literals::operator""sv;
using web::testing::ask;

namespace {

// A heap that can be full.
bool heap_is_full = false;
template <class T>
struct small_heap : std::allocator<T> {
  small_heap() = default;
  template <class U>
  small_heap(const small_heap<U>&) noexcept {} // NOLINT(google-explicit-constructor)
  template <class U>
  struct rebind {
    using other = small_heap<U>;
  };
  T* allocate(std::size_t n) {
    if (heap_is_full)
      throw std::bad_alloc();
    return std::allocator<T>::allocate(n);
  }
};

struct wish {
  std::string name;
  double wanted = 0;
  static constexpr auto json = json::members(json::at_most(20, &wish::name), json::refuse_unknown);

  std::optional<web::problem> check() const {
    if (name.empty())
      return web::problem{"a room needs a name", "/name"};
    if (name == "raw")
      return web::problem{"\xff", ""}; // no text that JSON can hold
    if (name == "throws")
      throw std::runtime_error("the check's own");
    if (wanted < 5 || wanted > 30)
      return web::problem{"between 5 and 30", "/wanted"};
    return std::nullopt;
  }
};

struct point {
  int across = 0, down = 0;
  static constexpr auto json = json::fields("x", &point::across, "y", &point::down);
};

struct looked_at {
  std::span<const point> points;
  std::span<const std::string_view> names;
  static constexpr auto json =
      json::fields("points", &looked_at::points, "names", &looked_at::names);
};

struct kept {
  std::vector<int, small_heap<int>> numbers;
  static constexpr auto json = json::fields("numbers", &kept::numbers);
};

// A check() that never throws, of a type that takes no heap: the binding is noexcept.
struct quiet {
  int number = 0;
  static constexpr auto json = json::fields("n", &quiet::number);
  std::optional<web::problem> check() const noexcept {
    return number < 0 ? std::optional(web::problem{"not below 0", "/n"}) : std::nullopt;
  }
};

// The same of a type that takes heap: it can throw all the same.
struct named {
  std::string name;
  static constexpr auto json = json::members();
  std::optional<web::problem> check() const noexcept { return std::nullopt; }
};

// A list whose elements have a check(): the body's own asks them.
struct several {
  std::vector<quiet> list;
  static constexpr auto json = json::fields("list", &several::list);
  std::optional<web::problem> check() const {
    for (const quiet& one : list)
      if (one.check())
        return web::problem{"one is below 0", "/list"};
    return std::nullopt;
  }
};

struct state {
  int called = 0;
  std::vector<wish> wishes;
};

std::string_view add(state& s, const wish& w) {
  ++s.called;
  s.wishes.push_back(w);
  return "added";
}
std::vector<wish> all(const state& s) { return s.wishes; }
json::bounded<point, 2> corners() {
  json::bounded<point, 2> out;
  (void)out.push_back({1, 2});
  return out;
}
std::array<point, 2> both() { return {point{1, 2}, point{3, 4}}; }
web::result<std::vector<point>, web::not_found_t> found(std::uint32_t n) {
  if (n > 9)
    return web::not_found();
  return std::vector<point>(n);
}
point sum(state& s, const looked_at& in) {
  ++s.called;
  point out;
  for (const point& p : in.points) {
    out.across += p.across;
    out.down += p.down;
  }
  for (const std::string_view name : in.names)
    out.across += static_cast<int>(name.size());
  return out;
}
std::string_view keep(state& s, const kept& in) {
  ++s.called;
  return in.numbers.size() == 3 ? "three" : "other";
}
std::string_view hush(const quiet&) { return "quiet"; }
std::string_view many(const several&) { return "many"; }
web::created_with<point> placed() { return web::created(point{1, 2}, "/points/1"); }
std::string_view fails() { throw std::runtime_error("a handler's"); }

using api =
    web::routes<web::post<"/wishes", add>, web::get<"/wishes", all>, web::get<"/corners", corners>,
                web::get<"/both", both>, web::get<"/points/{n}", found>, web::post<"/sum", sum>,
                web::post<"/keep", keep>, web::post<"/quiet", hush>, web::post<"/many", many>,
                web::post<"/points", placed>, web::get<"/fails", fails>>;

struct fixture {
  state kept;
  web::router<api, state> app{kept};
};

const std::string big(70000, 'x');
struct text {
  std::string_view all;
  static constexpr auto json = json::fields("all", &text::all);
};
text large() { return {big}; }
text small() { return {std::string_view(big).substr(0, 60000)}; }

} // namespace

TEST_CASE("web json containers: a body's strings and lists are its own") {
  fixture f;
  const auto got = ask(f.app, "POST", "/wishes", R"({"name":"kitchen by the sea","wanted":21})");
  CHECK_EQ(got.status, 200);
  CHECK_EQ(got.body, "added");
  REQUIRE(f.kept.wishes.size() == 1);
  CHECK_EQ(f.kept.wishes[0].name, "kitchen by the sea"); // after the request is gone
  const auto list = ask(f.app, "GET", "/wishes");
  CHECK_EQ(list.status, 200);
  CHECK_EQ(list.content_type, "application/json");
  CHECK_EQ(list.body, R"([{"name":"kitchen by the sea","wanted":21}])");
}

TEST_CASE("web json containers: at_most holds for a body") {
  fixture f;
  const auto got = ask(f.app, "POST", "/wishes", R"({"name":"a name of 21 letters.","wanted":21})");
  CHECK_EQ(got.status, 400);
  CHECK(got.body.find(R"("pointer":"/name")") != std::string::npos);
  CHECK_EQ(f.kept.called, 0);
}

TEST_CASE("web json containers: a list that is a result is an array") {
  fixture f;
  CHECK_EQ(ask(f.app, "GET", "/corners").body, R"([{"x":1,"y":2}])");
  CHECK_EQ(ask(f.app, "GET", "/both").body, R"([{"x":1,"y":2},{"x":3,"y":4}])");
  CHECK_EQ(ask(f.app, "GET", "/points/1").body, R"([{"x":0,"y":0}])");
  CHECK_EQ(ask(f.app, "GET", "/points/0").body, "[]");
  CHECK_EQ(ask(f.app, "GET", "/points/10").status, 404);
}

TEST_CASE("web json containers: a span has its elements in the request's arena") {
  fixture f;
  const auto got = ask(f.app, "POST", "/sum",
                       "{\"points\":[{\"x\":1,\"y\":2},{\"x\":3,\"y\":4}],"
                       "\"names\":[\"ab\",\"\x5cn\"]}");
  CHECK_EQ(got.status, 200);
  CHECK_EQ(got.body, R"({"x":7,"y":6})");
}

TEST_CASE("web json containers: a full heap is 503, and the next request is answered") {
  fixture f;
  heap_is_full = true;
  const auto got = ask(f.app, "POST", "/keep", R"({"numbers":[1,2,3]})");
  heap_is_full = false;
  CHECK_EQ(got.status, 503);
  CHECK_EQ(got.body, "Service Unavailable\n");
  CHECK_EQ(f.kept.called, 0);
  CHECK_EQ(f.app.stats().refused, 1u);
  CHECK_EQ(ask(f.app, "POST", "/keep", R"({"numbers":[1,2,3]})").body, "three");
}

TEST_CASE("web json containers: what check() finds is a 422, and no handler sees it") {
  fixture f;
  const auto got = ask(f.app, "POST", "/wishes", R"({"name":"attic","wanted":95})");
  CHECK_EQ(got.status, 422);
  CHECK_EQ(got.content_type, "application/problem+json");
  CHECK_EQ(got.body, R"({"title":"Unprocessable Content","status":422,)"
                     R"("detail":"between 5 and 30","pointer":"/wanted"})");
  CHECK_EQ(ask(f.app, "POST", "/wishes", R"({"name":"","wanted":20})").status, 422);
  // What is no wish at all is refused before check() is asked.
  CHECK_EQ(ask(f.app, "POST", "/wishes", R"({"name":""})").status, 400);
  CHECK_EQ(f.kept.called, 0);
  CHECK_EQ(ask(f.app, "POST", "/quiet", R"({"n":-1})").status, 422);
  CHECK_EQ(ask(f.app, "POST", "/quiet", R"({"n":1})").body, "quiet");
  CHECK_EQ(ask(f.app, "POST", "/many", R"({"list":[{"n":1},{"n":-1}]})").status, 422);
  CHECK_EQ(ask(f.app, "POST", "/many", R"({"list":[{"n":1}]})").body, "many");
}

TEST_CASE("web json containers: ask sends the host and the type of body that it is told") {
  using here = web::routes<web::post<"/", hush, web::host<"127.0.0.1">>>;
  web::router<here> app;
  CHECK_EQ(ask(app, "POST", "/", R"({"n":1})").status, 404);
  CHECK_EQ(ask(app, "POST", "/", R"({"n":1})", {.host = "127.0.0.1"}).status, 200);
  fixture f;
  CHECK_EQ(ask(f.app, "POST", "/quiet", R"({"n":1})", {.content_type = "text/plain"}).status, 415);
  CHECK_EQ(ask(f.app, "POST", "/quiet", R"({"n":1})", {.content_type = ""}).status, 415);
  const auto made = ask(f.app, "POST", "/points");
  CHECK_EQ(made.status, 201);
  CHECK_EQ(made.location, "/points/1");
  CHECK(ask(f.app, "POST", "/quiet", R"({"n":1})").location.empty());
}

struct guest {
  int number = 0;
};
web::result<guest, web::unauthorized_t<"Bearer">> knocks(web::field<"authorization"> given) {
  if (given.value == "Bearer throws")
    throw std::runtime_error("the filter's");
  if (given.value != "Bearer seven")
    return web::unauthorized<"Bearer">();
  return guest{7};
}
point greets(const guest& who, const point& sent) { return {who.number, sent.down}; }

TEST_CASE("web json containers: ask of a table with a filter gives the filter's answer") {
  using house = web::routes<
      web::get<"/open", corners>,
      web::group<"/in", web::filter<knocks>, web::post<"", greets>, web::get<"/fails", fails>>>;
  web::router<house> app;
  CHECK_EQ(ask(app, "GET", "/open").body, R"([{"x":1,"y":2}])");
  const auto nobody = ask(app, "POST", "/in", R"({"x":1,"y":2})");
  CHECK_EQ(nobody.status, 401);
  CHECK_EQ(nobody.body, "Unauthorized\n");
  const web::testing::ask_options seven{.authorization = "Bearer seven"};
  CHECK_EQ(ask(app, "POST", "/in", R"({"x":1,"y":2})", seven).body, R"({"x":7,"y":2})");
  CHECK_EQ(ask(app, "POST", "/in", "{", seven).status, 400);
  for (const bool in_filter : {true, false}) {
    std::string said;
    try {
      (void)(in_filter ? ask(app, "POST", "/in", "{}", {.authorization = "Bearer throws"})
                       : ask(app, "GET", "/in/fails", {}, seven));
    } catch (const std::runtime_error& e) {
      said = e.what();
    }
    CHECK_EQ(said, in_filter ? "the filter's"sv : "a handler's"sv);
  }
}

TEST_CASE("web json containers: a problem that is no text is its status alone") {
  fixture f;
  const auto got = ask(f.app, "POST", "/wishes", R"({"name":"raw","wanted":20})");
  CHECK_EQ(got.status, 422);
  CHECK_EQ(got.body, "Unprocessable Content\n");
}

TEST_CASE("web json containers: what check() throws leaves as a handler's exception does") {
  fixture f;
  for (const bool in_check : {true, false}) {
    std::string said;
    try {
      (void)(in_check ? ask(f.app, "POST", "/wishes", R"({"name":"throws","wanted":20})")
                      : ask(f.app, "GET", "/fails"));
    } catch (const std::runtime_error& e) {
      said = e.what();
    }
    CHECK_EQ(said, in_check ? "the check's own"sv : "a handler's"sv);
  }
}

TEST_CASE("web json containers: only a type that can throw pays for it") {
  CHECK(web::json_detail::binds_without_throw<point>());
  CHECK(web::json_detail::binds_without_throw<quiet>());
  CHECK(web::json_detail::binds_without_throw<looked_at>());
  CHECK(!web::json_detail::binds_without_throw<wish>());
  CHECK(!web::json_detail::binds_without_throw<kept>());
  CHECK(!web::json_detail::binds_without_throw<named>());
}

// A list that makes its elements as it is gone through and can only be moved, as a database's
// rows are: into a struct, alone, inside a web::result and inside web::created.
struct counted {
  std::unique_ptr<int> count = std::make_unique<int>(0);
  struct iterator {
    int at = 0;
    point operator*() const { return {at}; }
    iterator& operator++() {
      ++at;
      return *this;
    }
    bool operator==(const iterator&) const = default;
  };
  [[nodiscard]] std::size_t size() const { return static_cast<std::size_t>(*count); }
  [[nodiscard]] iterator begin() const { return {0}; }
  [[nodiscard]] iterator end() const { return {*count}; }
};
struct counted_page {
  counted found;
  std::optional<int> next;
  static constexpr auto json = json::members(json::null_when_empty(&counted_page::next));
};
counted alone() { return {std::make_unique<int>(2)}; }
counted_page inside() { return {alone(), std::nullopt}; }
web::result<counted, web::not_found_t> perhaps() { return alone(); }
web::result<counted_page, web::not_found_t> perhaps_inside() { return inside(); }
web::created_with<counted_page> new_one() { return web::created(inside(), "/counted/1"); }

TEST_CASE("web json containers: a result that can only be moved, and a list made as it is read") {
  using lists = web::routes<web::get<"/alone", alone>, web::get<"/inside", inside>,
                            web::get<"/perhaps", perhaps>, web::get<"/both", perhaps_inside>,
                            web::post<"/new", new_one>>;
  web::router<lists> app;
  const std::string two = ask(app, "GET", "/alone").body;
  CHECK_EQ(two, json::to_text(alone()));
  CHECK_EQ(two.front(), '[');
  CHECK_EQ(ask(app, "GET", "/inside").body, R"({"found":)" + two + R"(,"next":null})");
  CHECK_EQ(ask(app, "GET", "/perhaps").body, two);
  CHECK_EQ(ask(app, "GET", "/both").body, ask(app, "GET", "/inside").body);
  const auto made = ask(app, "POST", "/new");
  CHECK_EQ(made.status, 201);
  CHECK_EQ(made.body, ask(app, "GET", "/inside").body);
  CHECK_EQ(made.content_type, "application/json");
}

TEST_CASE("web json containers: an answer past the test's room is a 500") {
  web::router<web::routes<web::get<"/large", large>, web::get<"/small", small>>> app;
  CHECK_EQ(ask(app, "GET", "/large").status, 500);
  CHECK_EQ(ask(app, "GET", "/small").body.size(), 60000 + R"({"all":""})"sv.size());
}
