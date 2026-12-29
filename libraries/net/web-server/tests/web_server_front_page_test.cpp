// What a browser gets that opens a server's address with nothing behind it: the table's own front
// page, or the way to its first page, or nothing more than any other path.
#include "lamp_house.hpp"

#include <vtr/testing/testing.hpp>
#include <vtr/web/testing/caller.hpp>

using namespace lamp_house;

namespace {

std::string_view text() { return "a page"; }
std::string_view named(std::string_view name) { return name; }
task<void> ticks(web::event_writer& out) { (void)co_await out.send({.data = "tick"}); }
std::string_view all_of_it(std::string_view rest) { return rest.empty() ? "the front" : rest; }

// What GET / gives of a table that needs no state: "302 /porch", or the status and the body.
template <class Api>
std::string front_of() {
  made_up_network net;
  house home{.loop = &net.loop()};
  const auto got = [&] {
    if constexpr (web::detail::is_used<Api, house>)
      return web::testing::caller<Api>(net, home).get("/");
    else
      return web::testing::caller<Api>(net).get("/");
  }();
  const auto where = got.field("Location");
  return std::to_string(got.status) + " " + (where.empty() ? got.body : std::string(where));
}
template <class... Items>
std::string front_with() {
  return front_of<web::routes<Items...>>();
}

struct lights : web::routes<web::put<"/on", turn_on>, web::get<"/lights", text>> {};
struct house_api : web::routes<lights, web::get<"/heating", text>> {};

struct guest {
  int number = 0;
};
web::result<guest, web::forbidden_t> nobody() { return web::forbidden(); }
web::result<guest, web::forbidden_t> anybody() { return guest{1}; }
// A page in 20 groups without a prefix.
template <int Depth>
struct deep {
  using type = web::group<"", typename deep<Depth - 1>::type>;
};
template <>
struct deep<0> {
  using type = web::get<"/porch", text>;
};

} // namespace

TEST_CASE("web server front page: the address alone leads to the first page of the table") {
  scene at;
  play(at, [](scene& on) -> task<void> {
    on.got.push_back(co_await answer_to(on.net, get("/")));
    on.got.push_back(co_await answer_to(on.net, get("/?from=mail")));
    on.got.push_back(co_await answer_to(on.net, "HEAD / HTTP/1.1\r\nHost: localhost\r\n\r\n"));
    on.got.push_back(co_await answer_to(
        on.net, "POST / HTTP/1.1\r\nHost: localhost\r\nContent-Length: 0\r\n\r\n"));
    on.got.push_back(co_await answer_to(on.net, get("/", "lamp.example")));
    on.got.push_back(co_await answer_to(on.net, get("/nowhere")));
    on.stop();
  });
  REQUIRE(at.got.size() == 6u);
  for (std::size_t i = 0; i < 3; ++i) {
    CHECK(at.got[i].starts_with("HTTP/1.1 302"));
    CHECK(has(at.got[i], "\r\nLocation: /porch\r\n"));
  }
  CHECK(at.got[0].ends_with("\r\n\r\nThe page is at /porch\n"));
  CHECK(has(at.got[0], "\r\nContent-Type: text/plain; charset=utf-8\r\n"));
  CHECK(at.got[2].ends_with("\r\n\r\n")); // a HEAD has no content
  CHECK(at.got[3].starts_with("HTTP/1.1 405"));
  CHECK(at.got[4].starts_with("HTTP/1.1 421")); // the name that only points here is refused first
  CHECK(at.got[5].starts_with("HTTP/1.1 404"));
}

TEST_CASE("web server front page: a table that takes / itself is served as it is") {
  CHECK_EQ((front_with<web::get<"/porch", text>, web::get<"/", text>>()), "200 a page");
  CHECK_EQ((front_with<web::get<"/porch", text>, web::get<"/{rest...}", all_of_it>>()),
           "200 the front");
  // Whoever has a HEAD for it has thought of it.
  CHECK(front_with<web::get<"/porch", text>, web::head<"/", text>>().starts_with("405"));
  // This one is the front page of some hosts, and the others get what the table gives.
  CHECK(front_with<web::get<"/porch", text>, web::get<"/", text, web::host<"other.example">>>()
            .starts_with("404"));
}

TEST_CASE("web server front page: another method at / leaves room for it") {
  CHECK_EQ((front_with<web::post<"/", text>, web::get<"/porch", text>>()), "302 /porch");
}

TEST_CASE("web server front page: a parameter, a predicate, a stream and a change are no page") {
  CHECK(front_with<web::get<"/lamps/{name}", named>>().starts_with("404"));
  CHECK(front_with<web::get<"/files/{rest...}", all_of_it>>().starts_with("404"));
  CHECK(front_with<web::events<"/news", ticks>>().starts_with("404"));
  CHECK(front_with<web::put<"/porch/on", turn_on>>().starts_with("404"));
  CHECK(front_with<web::get<"/porch", text, web::host<"other.example">>>().starts_with("404"));
  CHECK_EQ((front_with<web::put<"/on", turn_on>, web::events<"/news", ticks>,
                       web::get<"/lamps/{name}", named>,
                       web::get<"/old", text, web::host<"other.example">>, web::get<"/new", text>,
                       web::get<"/later", text>>()),
           "302 /new");
}

TEST_CASE("web server front page: it is found in groups and in tables of tables") {
  CHECK_EQ((front_with<web::group<"/house", web::group<"/lamps", web::get<"/porch", text>>>>()),
           "302 /house/lamps/porch");
  CHECK_EQ((front_with<web::group<"/house", web::get<"", text>>>()), "302 /house");
  CHECK_EQ(front_of<house_api>(), "302 /lights");
  // What is the whole path of a group is not the front page of the server.
  CHECK_EQ((front_with<web::group<"/files", web::get<"/{rest...}", all_of_it>>,
                       web::get<"/porch", text>>()),
           "302 /porch");
  CHECK(front_with<web::group<"/{name}", web::get<"/porch", named>>>().starts_with("404"));
  CHECK_EQ((front_with<web::get<"/{name}", named>, web::get<"/porch", text>>()), "302 /porch");
}

TEST_CASE("web server front page: a page behind a filter is not the one, and / may have a filter") {
  using bills = web::group<"/me", web::filter<nobody>, web::get<"/bills", text>,
                           web::group<"/more", web::get<"/old", text>>>;
  CHECK_EQ((front_with<bills, web::get<"/porch", text>>()), "302 /porch");
  CHECK(front_with<bills>().starts_with("404"));
  CHECK(front_with<web::group<"", web::filter<nobody>, web::get<"/", text>>,
                   web::get<"/porch", text>>()
            .starts_with("403"));
  CHECK_EQ((front_with<web::group<"", web::filter<anybody>, web::get<"/", text>>,
                       web::get<"/porch", text>>()),
           "200 a page");
  CHECK_EQ((front_with<deep<20>::type>()), "302 /porch");
}

TEST_CASE("web server front page: an API with a form of its own says there that nothing is there") {
  struct own_form {
    static std::string_view answer_refusal(const web::refused&) noexcept { return "nothing"; }
  };
  made_up_network net;
  constexpr own_form says;
  const auto got = web::testing::caller<web::routes<web::get<"/porch", text>>>(net, says).get("/");
  CHECK_EQ(got.status, 404);
  CHECK_EQ(got.body, "nothing");
  CHECK_EQ((web::detail::opened_at<web::routes<web::get<"/porch", text>>, const own_form>()), "/");
}

TEST_CASE("web server front page: the lines have its address, unless it is long") {
  using web::detail::opened_at;
  CHECK_EQ(opened_at<lamp_api>(), "/porch");
  CHECK_EQ((opened_at<web::routes<web::get<"/porch", text>, web::get<"/", text>>>()), "/");
  CHECK_EQ((opened_at<web::routes<web::events<"/news", ticks>>>()), "/");
  using at_most = web::routes<web::get<"/234567890123456789012345678901234567890", text>>;
  using longer = web::routes<web::get<"/2345678901234567890123456789012345678901", text>>;
  CHECK_EQ(opened_at<at_most>().size(), web::detail::most_of_a_page);
  CHECK_EQ(opened_at<longer>(), "/");
  CHECK_EQ(front_of<longer>(), "302 /2345678901234567890123456789012345678901");
}

namespace {
// A machine without an operating system, which has its address from the start.
struct board : made_up_network {
  static constexpr bool has_loopback = false;
  [[nodiscard]] std::optional<io::ipv6_address> own_address() const noexcept { return here; }
};
} // namespace

TEST_CASE("web server front page: a machine without an operating system has it too") {
  scene_on<board> at;
  play(at, [](scene_on<board>& on) -> task<void> {
    (void)co_await on.sleep(2_s);
    on.got.push_back(co_await answer_to(on.net, get("/", "lamp.example")));
    on.stop();
  });
  CHECK(has(at.got.at(0), "\r\nLocation: /porch\r\n"));
  REQUIRE(at.net.told().size() == 1u);
  CHECK_EQ(at.net.told()[0], "serving on http://127.0.0.1:8080/porch");
}
