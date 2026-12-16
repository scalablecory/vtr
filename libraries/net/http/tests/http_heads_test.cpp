// Heads as types (prepared.hpp: head_type, prepared_head): a head prepared at compile time
// with its status line and Content-Type is byte for byte the head the connection writes
// without it, Date and Server included, for a status with content and one without.
#include "http_fixture.hpp"
#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vtr/http/prepared.hpp>
#include <vtr/testing/testing.hpp>

namespace {

// A status with the default text Content-Type, or without content none (http::head_type).
template <std::uint16_t Code>
struct text_head {
  static constexpr std::uint16_t status = Code;
  static constexpr auto fields() noexcept {
    if constexpr (Code == 204)
      return std::array<http::field, 0>{};
    else
      return std::array{http::field{"Content-Type", http::default_content_type()}};
  }
};

// /head/C uses text_head<C>'s image, /runtime/C sets the same status and body at run time;
// a wall clock, so both carry Date.
struct heads_handler {
  [[nodiscard]] std::int64_t unix_time() const noexcept { return 784111777; }
  void operator()(const http::request& rq, http::response& rs) {
    const std::string_view path = rq.path();
    const bool head = path.starts_with("/head/");
    const std::string_view code = path.substr(head ? 6 : 9);
    if (code == "200") {
      if (head)
        CHECK(rs.use(http::prepared_head<text_head<200>>));
      rs.write("same");
    } else if (code == "404") {
      if (head)
        CHECK(rs.use(http::prepared_head<text_head<404>>));
      rs.status = 404;
      rs.write("Not Found\n");
    } else if (code == "204") {
      if (head)
        CHECK(rs.use(http::prepared_head<text_head<204>>));
      rs.status = 204;
    }
  }
};

} // namespace

TEST_CASE("http: a head prepared with its status and Content-Type is the head written without "
          "it, byte for byte") {
  fixture_t<heads_handler> f;
  f.cfg.server_name = "vtr";
  for (const std::string_view code : {"200", "404", "204"}) {
    std::string prepared, runtime;
    REQUIRE(f.run(
        exchange(f, "GET /head/" + std::string(code) + " HTTP/1.1\r\nHost: a\r\n\r\n", &prepared)));
    REQUIRE(f.run(exchange(f, "GET /runtime/" + std::string(code) + " HTTP/1.1\r\nHost: a\r\n\r\n",
                           &runtime)));
    CHECK(prepared.starts_with("HTTP/1.1 " + std::string(code)));
    CHECK_EQ(count(prepared, "\r\nDate: Sun, 06 Nov 1994 08:49:37 GMT\r\n"), 1u);
    CHECK_EQ(prepared, runtime);
  }
}

TEST_CASE("http: a head type's image is its status line and fields") {
  CHECK_EQ(std::string_view(http::prepared_head<text_head<200>>.view().image),
           std::string_view("HTTP/1.1 200 OK\r\nContent-Type: text/plain; charset=utf-8\r\n"));
  CHECK_EQ(http::prepared_head<text_head<200>>.status, 200);
  CHECK(http::prepared_head<text_head<200>>.view().has(http::has_content_type));
  CHECK_EQ(std::string_view(http::prepared_head<text_head<204>>.view().image),
           std::string_view("HTTP/1.1 204 No Content\r\n"));
}
