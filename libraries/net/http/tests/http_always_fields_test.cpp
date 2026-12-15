// A handler's always_fields (http::fielded_handler, decision 0108 item 17: the host's
// Alt-Svc): a prepared field set on every response head, the handler's, an error answer's
// and the parser's refusal's; the sets a connection refuses; and a handler without them,
// which the server treats as before (a compile-time choice).
#include "http_fixture.hpp"
#include <array>
#include <string>
#include <vtr/testing/testing.hpp>

namespace {
constexpr auto alt_svc =
    http::prepare([] { return std::array{http::field{"Alt-Svc", "h2=\":443\"; ma=86400"}}; });
constexpr std::string_view alt_svc_line = "\r\nAlt-Svc: h2=\":443\"; ma=86400\r\n";

// echo_handler with the host's fields.
struct fielded_echo : echo_handler {
  http::prepared_view fields = alt_svc.view();
  [[nodiscard]] http::prepared_view always_fields() const noexcept { return fields; }
};
} // namespace

TEST_CASE("http: a handler's always_fields go on every response head, error answers included") {
  fixture_t<fielded_echo> f;
  std::string reply;
  REQUIRE(f.run(exchange(f,
                         "GET /a HTTP/1.1\r\nHost: a\r\n\r\n"
                         "GET /missing HTTP/1.1\r\nHost: a\r\n\r\n",
                         &reply)));
  CHECK_EQ(count(reply, "HTTP/1.1 200 OK\r\n"), 1u);
  CHECK_EQ(count(reply, "HTTP/1.1 404 Not Found\r\n"), 1u);
  CHECK_EQ(count(reply, alt_svc_line), 2u);
  std::string refused;
  REQUIRE(f.run(exchange(f, "GET /a HTTP/1.1\r\nHost: a\r\nBad Field: x\r\n\r\n", &refused)));
  CHECK_EQ(count(refused, "HTTP/1.1 400 Bad Request\r\n"), 1u);
  CHECK_EQ(count(refused, alt_svc_line), 1u);
}

TEST_CASE("http: a handler without always_fields is no fielded_handler, and its heads have none") {
  CHECK(!http::fielded_handler<echo_handler>);
  CHECK(http::fielded_handler<fielded_echo>);
  fixture f;
  std::string reply;
  REQUIRE(f.run(exchange(f, "GET /a HTTP/1.1\r\nHost: a\r\n\r\n", &reply)));
  CHECK_EQ(count(reply, "Alt-Svc"), 0u);
}

TEST_CASE("http: a handler whose always_fields hold a status line, Server or Content-Type is "
          "refused, the connection closed at once") {
  static constexpr auto with_server =
      http::prepare([] { return std::array{http::field{"Server", "x"}}; });
  static constexpr auto with_type =
      http::prepare([] { return std::array{http::field{"Content-Type", "text/plain"}}; });
  static constexpr auto with_status =
      http::prepare_response<200>([] { return std::array{http::field{"X-A", "1"}}; });
  fielded_echo good;
  CHECK(http::handler_fields_ok(good));
  CHECK(http::handler_fields_ok(echo_handler{}));
  std::uint64_t refused = 0;
  for (const http::prepared_view bad : {with_server.view(), with_type.view(), with_status.view()}) {
    fixture_t<fielded_echo> f;
    f.h.fields = bad;
    CHECK(!http::handler_fields_ok(f.h));
    std::string reply;
    REQUIRE(f.run(exchange(f, "GET /a HTTP/1.1\r\nHost: a\r\n\r\n", &reply)));
    CHECK_EQ(reply.size(), 0u);
    refused += f.stats.invalid_config;
  }
  CHECK_EQ(refused, 3u);
}
