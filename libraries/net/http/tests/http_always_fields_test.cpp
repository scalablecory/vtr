// server_config::always_fields (decision 0108 item 17: the host's Alt-Svc): a prepared field
// set on every response head, the handler's, an error answer's and the parser's refusal's,
// and the sets valid() refuses.
#include "http_fixture.hpp"
#include <array>
#include <string>
#include <vtr/testing/testing.hpp>

namespace {
constexpr auto alt_svc =
    http::prepare([] { return std::array{http::field{"Alt-Svc", "h2=\":443\"; ma=86400"}}; });
constexpr std::string_view alt_svc_line = "\r\nAlt-Svc: h2=\":443\"; ma=86400\r\n";
} // namespace

TEST_CASE("http: always_fields go on every response head, error answers included") {
  fixture f;
  f.cfg.always_fields = alt_svc.view();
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

TEST_CASE("http: without always_fields a response head has none") {
  fixture f;
  std::string reply;
  REQUIRE(f.run(exchange(f, "GET /a HTTP/1.1\r\nHost: a\r\n\r\n", &reply)));
  CHECK_EQ(count(reply, "Alt-Svc"), 0u);
}

TEST_CASE("http server_config: always_fields holding a status line, Server or Content-Type are "
          "refused") {
  static constexpr auto with_server =
      http::prepare([] { return std::array{http::field{"Server", "x"}}; });
  static constexpr auto with_type =
      http::prepare([] { return std::array{http::field{"Content-Type", "text/plain"}}; });
  static constexpr auto with_status =
      http::prepare_response<200>([] { return std::array{http::field{"X-A", "1"}}; });
  http::server_config cfg;
  CHECK(cfg.valid());
  cfg.always_fields = alt_svc.view();
  CHECK(cfg.valid());
  for (const http::prepared_view bad : {with_server.view(), with_type.view(), with_status.view()}) {
    cfg.always_fields = bad;
    CHECK(!cfg.valid());
  }
}
