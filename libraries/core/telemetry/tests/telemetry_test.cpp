#include <string>
#include <vtr/telemetry/counters.hpp>
#include <vtr/testing/testing.hpp>

namespace {
void append(void* ctx, std::string_view s) noexcept { static_cast<std::string*>(ctx)->append(s); }
} // namespace

TEST_CASE("telemetry: dump writes one line per counter") {
  const vtr::telemetry::counter c[] = {{"zero", 0}, {"max", ~std::uint64_t{0}}, {"seven", 7}};
  std::string out;
  vtr::telemetry::dump("g", c, append, &out);
  CHECK_EQ(out, std::string("g.zero 0\ng.max 18446744073709551615\ng.seven 7\n"));
}

TEST_CASE("telemetry: an overlong name is cut, the value is kept") {
  const std::string name(200, 'n');
  const vtr::telemetry::counter c[] = {{name, 42}};
  std::string out;
  vtr::telemetry::dump("group", c, append, &out);
  CHECK(out.size() <= 128);
  CHECK(out.ends_with(" 42\n") || out.ends_with("n42\n"));
}

TEST_CASE("telemetry: a gauge is marked, a counter is not") {
  const vtr::telemetry::metric m[] = {{"requests", 5}, vtr::telemetry::gauge("active", 3)};
  std::string out;
  vtr::telemetry::dump("http", m, append, &out);
  CHECK_EQ(out, std::string("http.requests 5\nhttp.active 3 gauge\n"));
}

TEST_CASE("telemetry: an overlong gauge name is cut, the value and the kind are kept") {
  const std::string name(200, 'n');
  const vtr::telemetry::metric m[] = {vtr::telemetry::gauge(name, ~std::uint64_t{0})};
  std::string out;
  vtr::telemetry::dump("group", m, append, &out);
  CHECK(out.size() <= vtr::telemetry::max_line);
  CHECK(out.ends_with(" 18446744073709551615 gauge\n"));
}

TEST_CASE("telemetry: bytes outside the name alphabet are written as underscores") {
  const vtr::telemetry::metric m[] = {{"bad name\n7", 1}};
  std::string out;
  vtr::telemetry::dump("Pool.x", m, append, &out);
  CHECK_EQ(out, std::string("_ool.x.bad_name_7 1\n"));
}

TEST_CASE("telemetry: report composes sources in order") {
  std::string out;
  const vtr::telemetry::text_emitter emit{append, &out};
  auto a = [](auto& e) {
    const vtr::telemetry::metric m[] = {{"x", 1}};
    e("a", std::span<const vtr::telemetry::metric>(m));
  };
  auto b = [](auto& e) {
    const vtr::telemetry::metric m[] = {vtr::telemetry::gauge("y", 2)};
    e("b", std::span<const vtr::telemetry::metric>(m));
  };
  vtr::telemetry::report(emit, a, b);
  CHECK_EQ(out, std::string("a.x 1\nb.y 2 gauge\n"));
}

TEST_CASE("telemetry: accumulate adds per-core metrics and saturates") {
  vtr::telemetry::metric total[] = {{"x", 1}, vtr::telemetry::gauge("y", ~std::uint64_t{0} - 1)};
  const vtr::telemetry::metric core[] = {{"x", 4}, vtr::telemetry::gauge("y", 5)};
  REQUIRE(vtr::telemetry::accumulate(total, core));
  CHECK_EQ(total[0].value, 5u);
  CHECK_EQ(total[1].value, ~std::uint64_t{0});
}

TEST_CASE("telemetry: a peak is marked and accumulates as the largest, not the sum") {
  std::string out;
  const vtr::telemetry::metric one[] = {vtr::telemetry::peak("ready_high_water", 7)};
  vtr::telemetry::dump("exec", one, append, &out);
  CHECK_EQ(out, std::string("exec.ready_high_water 7 peak\n"));
  vtr::telemetry::metric total[] = {{"n", 2}, vtr::telemetry::peak("hw", 9)};
  const vtr::telemetry::metric core1[] = {{"n", 3}, vtr::telemetry::peak("hw", 4)};
  const vtr::telemetry::metric core2[] = {{"n", 1}, vtr::telemetry::peak("hw", 12)};
  REQUIRE(vtr::telemetry::accumulate(total, core1));
  CHECK_EQ(total[1].value, 9u);
  REQUIRE(vtr::telemetry::accumulate(total, core2));
  CHECK_EQ(total[0].value, 6u);
  CHECK_EQ(total[1].value, 12u);
  const vtr::telemetry::metric as_counter[] = {{"n", 1}, {"hw", 1}};
  CHECK(!vtr::telemetry::accumulate(total, as_counter));
}

TEST_CASE("telemetry: accumulate refuses lists that do not match") {
  vtr::telemetry::metric total[] = {{"x", 1}};
  const vtr::telemetry::metric other_name[] = {{"z", 4}};
  const vtr::telemetry::metric other_kind[] = {vtr::telemetry::gauge("x", 4)};
  const vtr::telemetry::metric longer[] = {{"x", 4}, {"y", 1}};
  CHECK(!vtr::telemetry::accumulate(total, other_name));
  CHECK(!vtr::telemetry::accumulate(total, other_kind));
  CHECK(!vtr::telemetry::accumulate(total, longer));
  CHECK_EQ(total[0].value, 1u);
}

TEST_CASE("telemetry: nothing is written for no counters") {
  std::string out;
  vtr::telemetry::dump("g", {}, append, &out);
  CHECK(out.empty());
}
