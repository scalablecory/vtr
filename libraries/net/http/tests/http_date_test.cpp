// parser.hpp's small helpers. The Date field's source (dated_handler and date_field, RFC
// 9110 6.6.1): a handler's unix_time() as std::int64_t, or as std::optional<std::int64_t>
// that is empty while its clock is not set (no Date then); http_test's served case shows
// the field. And a request head's version as an access log names it (version_text).
#include <cstdint>
#include <optional>
#include <string_view>
#include <vtr/http/parser.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;

namespace {
struct always {
  std::int64_t unix_time() const noexcept { return 784111777; }
};
struct maybe {
  std::optional<std::int64_t> time;
  std::optional<std::int64_t> unix_time() const noexcept { return time; }
};
struct none {};
struct wrong {
  std::string_view unix_time() const noexcept { return "now"; }
};
} // namespace

TEST_CASE("http: a Date source is an int64 or an optional int64 unix_time") {
  CHECK(http::dated_handler<always>);
  CHECK(http::dated_handler<maybe>);
  CHECK(!http::dated_handler<none>);
  CHECK(!http::dated_handler<wrong>);
}

TEST_CASE("http: date_field formats the time, and gives nothing while an optional is empty") {
  char out[29];
  CHECK(http::date_field(always{}, out) == "Sun, 06 Nov 1994 08:49:37 GMT");
  maybe m;
  CHECK(http::date_field(m, out).empty());
  m.time = 0;
  CHECK(http::date_field(m, out) == "Thu, 01 Jan 1970 00:00:00 GMT");
}

TEST_CASE("http: a head names its version as an access log does: HTTP/1.0, 1.1, 2 and 3") {
  http::request_head head; // as the HTTP/1.1 parser leaves it for each minor version
  CHECK_EQ(head.version_major, 1);
  CHECK_EQ(head.version_text(), "HTTP/1.1");
  head.version_minor = 0;
  CHECK_EQ(head.version_text(), "HTTP/1.0");
  head.version_major = 2; // as http2's server fills it
  CHECK_EQ(head.version_text(), "HTTP/2");
  head.version_major = 3;
  CHECK_EQ(head.version_text(), "HTTP/3");
}
