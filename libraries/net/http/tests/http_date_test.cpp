// parser.hpp's small helpers. The Date field's source (dated_handler and date_field, RFC
// 9110 6.6.1): a handler's unix_time() as std::int64_t, or as std::optional<std::int64_t>
// that is empty while its clock is not set (no Date then); http_test's served case shows
// the field. A request head's version as an access log names it (version_text). And the
// comparison of a Host field with an :authority that http2 and http3 share
// (detail::same_authority), and the standard statuses' reason phrases.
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

TEST_CASE("http: Host and :authority name one entity after RFC 3986 6.2's normalization "
          "(same_authority, for http2 and http3)") {
  struct row {
    std::string_view scheme, a, b;
    bool same;
  };
  const row rows[] = {
      {"https", "a.example", "A.Example", true},      // the host in any case
      {"https", "a.example", "a.example:443", true},  // the default port
      {"https", "a.example:", "a.example", true},     // an empty port
      {"https", "a.example:0443", "a.example", true}, // leading zeros
      {"https", "a.example", "%61.example", true},    // an unreserved octet encoded
      {"https", "a%2Cb", "a%2cb", true},              // hex digits in either case
      {"https", "[2001:db8::1]", "[2001:DB8::1]:443", true},
      {"http", "a.example:80", "a.example", true},
      {"https", "a.example", "b.example", false},    // another host
      {"https", "a.example", "a.example:80", false}, // http's port, not https's
      {"http", "a.example", "a.example:443", false},
      {"https", "a.example:8443", "a.example", false}, // another port
      {"https", "a,b", "a%2Cb", false},                // a reserved octet encoded
      {"https", "[2001:db8::1]", "[2001:db8::2]", false},
      {"x", "U@h", "u@h", false}, // userinfo keeps its case
      {"x", "u@h", "h", false},
      {"x", "@h", "h", false},                        // an empty userinfo is one
      {"https", "a.example", "a.example.org", false}, // a longer host
      {"https", "a.example.org", "a.example", false}, // a shorter host
      {"x", "a.example:443", "a.example", false},     // no default port for another scheme
  };
  for (const row& w : rows) {
    CHECK_EQ(http::detail::same_authority(w.a, w.b, w.scheme), w.same);
    CHECK_EQ(http::detail::same_authority(w.b, w.a, w.scheme), w.same); // either order
  }
}

TEST_CASE("http: the standard statuses have their reason phrase") {
  struct status_phrase {
    std::uint16_t status;
    std::string_view phrase;
  };
  static constexpr status_phrase cases[] = {
      {100, "Continue"},
      {101, "Switching Protocols"},
      {102, "Processing"},
      {103, "Early Hints"},
      {200, "OK"},
      {201, "Created"},
      {202, "Accepted"},
      {203, "Non-Authoritative Information"},
      {204, "No Content"},
      {205, "Reset Content"},
      {206, "Partial Content"},
      {207, "Multi-Status"},
      {208, "Already Reported"},
      {226, "IM Used"},
      {300, "Multiple Choices"},
      {301, "Moved Permanently"},
      {302, "Found"},
      {303, "See Other"},
      {304, "Not Modified"},
      {305, "Use Proxy"},
      {307, "Temporary Redirect"},
      {308, "Permanent Redirect"},
      {400, "Bad Request"},
      {401, "Unauthorized"},
      {402, "Payment Required"},
      {403, "Forbidden"},
      {404, "Not Found"},
      {405, "Method Not Allowed"},
      {406, "Not Acceptable"},
      {407, "Proxy Authentication Required"},
      {408, "Request Timeout"},
      {409, "Conflict"},
      {410, "Gone"},
      {411, "Length Required"},
      {412, "Precondition Failed"},
      {413, "Content Too Large"},
      {414, "URI Too Long"},
      {415, "Unsupported Media Type"},
      {416, "Range Not Satisfiable"},
      {417, "Expectation Failed"},
      {421, "Misdirected Request"},
      {422, "Unprocessable Content"},
      {423, "Locked"},
      {424, "Failed Dependency"},
      {425, "Too Early"},
      {426, "Upgrade Required"},
      {428, "Precondition Required"},
      {429, "Too Many Requests"},
      {431, "Request Header Fields Too Large"},
      {451, "Unavailable For Legal Reasons"},
      {500, "Internal Server Error"},
      {501, "Not Implemented"},
      {502, "Bad Gateway"},
      {503, "Service Unavailable"},
      {504, "Gateway Timeout"},
      {505, "HTTP Version Not Supported"},
      {506, "Variant Also Negotiates"},
      {507, "Insufficient Storage"},
      {508, "Loop Detected"},
      {510, "Not Extended"},
      {511, "Network Authentication Required"},
  };
  for (const status_phrase& item : cases)
    CHECK_EQ(http::reason_phrase(item.status), item.phrase);
  CHECK_EQ(http::reason_phrase(418), "Status");
  CHECK_EQ(http::reason_phrase(599), "Status");
}
