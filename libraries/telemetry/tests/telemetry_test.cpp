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

TEST_CASE("telemetry: nothing is written for no counters") {
  std::string out;
  vtr::telemetry::dump("g", {}, append, &out);
  CHECK(out.empty());
}
