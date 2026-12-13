// Prepared header sets (decision 0028): images built at compile time and at run time, and
// every refusal.
#include <vtr/http/prepared.hpp>
#include <vtr/testing/testing.hpp>

#include <array>
#include <string_view>

using namespace vtr;
using http::field;

namespace {
constexpr auto common = http::prepare(
    [] { return std::array{field{"Server", "vtr"}, field{"Cache-Control", "no-store"}}; });
constexpr auto ok = http::prepare_response<200>([] {
  return std::array{field{"Cache-Control", "no-store"}, field{"Content-Type", "text/html"}};
});
constexpr auto empty = http::prepare([] { return std::array<field, 0>{}; });
constexpr auto to_origin = http::prepare_request_fields(
    [] { return std::array{field{"Host", "example.com"}, field{"Accept", "*/*"}}; });

// The image is exactly the bytes: nothing else in the object's array.
static_assert(sizeof(common.bytes) ==
              std::string_view("Server: vtr\r\nCache-Control: no-store\r\n").size());
static_assert(std::string_view(common.bytes.data(), common.bytes.size()) ==
              "Server: vtr\r\nCache-Control: no-store\r\n");
static_assert(common.count == 2 && common.view().has(http::has_server) &&
              !common.view().has(http::has_content_type) && common.status == 0);
static_assert(ok.view().image ==
              "HTTP/1.1 200 OK\r\nCache-Control: no-store\r\nContent-Type: text/html\r\n");
static_assert(ok.status == 200 && ok.view().has(http::has_content_type));
static_assert(empty.view().empty() && empty.count == 0);
static_assert(to_origin.view().has(http::has_host) && to_origin.use == http::prepared_for::request);
// Each refusal is a compile-time error (static_assert in prepare); the same checks at run
// time are tested below. The run-time form is constexpr too:
static_assert([] {
  char out[64]{};
  const field f[] = {{"X-A", "1"}};
  auto v = http::prepare_into(f, out);
  return v && v->image == "X-A: 1\r\n";
}());
} // namespace

TEST_CASE("http prepared: a run-time set holds exactly its lines and what it contains") {
  char out[128];
  const field f[] = {{"Server", "vtr/1"}, {"X-Frame-Options", "DENY"}};
  auto v = http::prepare_into(f, out);
  REQUIRE(v.has_value());
  CHECK(v->image == "Server: vtr/1\r\nX-Frame-Options: DENY\r\n");
  CHECK_EQ(v->count, 2u);
  CHECK(v->has(http::has_server));
  CHECK(v->image.data() == out); // in the caller's storage
  auto r = http::prepare_response_into(404, f, out);
  REQUIRE(r.has_value());
  CHECK(r->image == "HTTP/1.1 404 Not Found\r\nServer: vtr/1\r\nX-Frame-Options: DENY\r\n");
  CHECK_EQ(r->status, 404u);
}

TEST_CASE("http prepared: invalid names and values are refused") {
  char out[128];
  for (const field& f :
       {field{"", "x"}, field{"Bad Name", "x"}, field{"X:Y", "x"}, field{"X", "a\rb"},
        field{"X", "a\nb"}, field{"X", std::string_view("a\0b", 3)}}) {
    const field one[] = {f};
    auto v = http::prepare_into(one, out);
    CHECK(!v && v.error() == http::prepare_error::invalid_field);
  }
}

TEST_CASE("http prepared: fields the connection writes itself are refused") {
  char out[128];
  for (std::string_view name :
       {"Content-Length", "transfer-encoding", "CONNECTION", "Date", "Host"}) {
    const field one[] = {{name, "1"}};
    auto v = http::prepare_into(one, out);
    CHECK(!v && v.error() == http::prepare_error::owned_field);
  }
  // A request set may hold Host, not the framing fields or Connection.
  const field host[] = {{"Host", "a"}, {"Date", "x"}};
  CHECK(http::prepare_into(host, out, http::prepared_for::request).has_value());
  const field cl[] = {{"Content-Length", "1"}};
  CHECK(!http::prepare_into(cl, out, http::prepared_for::request));
  // A response without content may not describe content.
  const field ct[] = {{"Content-Type", "text/plain"}};
  for (std::uint16_t s : {std::uint16_t{100}, std::uint16_t{204}, std::uint16_t{304}}) {
    auto v = http::prepare_response_into(s, ct, out);
    CHECK(!v && v.error() == http::prepare_error::owned_field);
  }
  CHECK(http::prepare_response_into(200, ct, out).has_value());
}

TEST_CASE("http prepared: a short buffer, a bad status and too many fields are refused") {
  char small[10];
  const field f[] = {{"Server", "vtr"}};
  auto v = http::prepare_into(f, small);
  CHECK(!v && v.error() == http::prepare_error::no_room);
  char exact[13]; // "Server: vtr\r\n"
  CHECK(http::prepare_into(f, exact).has_value());
  char out[128];
  for (std::uint16_t s : {std::uint16_t{0}, std::uint16_t{99}, std::uint16_t{1000}}) {
    auto r = http::prepare_response_into(s, f, out);
    CHECK(!r && r.error() == http::prepare_error::bad_status);
  }
  static std::array<field, 256> many;
  for (auto& m : many)
    m = {"X", "1"};
  static char big[256 * 8];
  auto t = http::prepare_into(many, big);
  CHECK(!t && t.error() == http::prepare_error::too_many);
  CHECK(http::prepare_into(std::span(many).first(255), big).has_value());
}
