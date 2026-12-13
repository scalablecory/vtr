// RFC 9218 priority parameters from a Structured Fields Dictionary (RFC 8941): urgency and
// incremental, unknown keys and parameters ignored, out-of-range values ignored, a
// malformed dictionary ignored as a whole.
#include <vtr/http2/priority.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr::http2;

namespace {
bool is(priority p, int u, bool i) { return p.urgency == u && p.incremental == i; }
} // namespace

TEST_CASE("priority: defaults, urgency and incremental (RFC 9218 4)") {
  CHECK(is(parse_priority(""), 3, false));
  CHECK(is(parse_priority("u=0"), 0, false));
  CHECK(is(parse_priority("u=7"), 7, false));
  CHECK(is(parse_priority("i"), 3, true));
  CHECK(is(parse_priority("i=?1"), 3, true));
  CHECK(is(parse_priority("i=?0"), 3, false));
  CHECK(is(parse_priority("u=1, i"), 1, true));
  CHECK(is(parse_priority("  u=2 ,i  "), 2, true));
  CHECK(is(parse_priority("i, u=6"), 6, true));
  static_assert(parse_priority("u=5, i").urgency == 5); // usable at compile time
}

TEST_CASE("priority: unknown keys, parameters and the last duplicate (RFC 8941 4.2.2)") {
  CHECK(is(parse_priority("x=1, u=2"), 2, false));
  CHECK(is(parse_priority("u=2;a=1;b=\"s\", i;q"), 2, true));
  CHECK(is(parse_priority("u=1, u=4"), 4, false));
  CHECK(is(parse_priority("x=(a b \"c\");p=1, u=0"), 0, false)); // an inner list
  CHECK(is(parse_priority("x=:aGVsbG8=:, x2=1.5, x3=*tok/en, u=6"), 6, false));
}

TEST_CASE("priority: out-of-range or mistyped values are ignored, the rest kept") {
  CHECK(is(parse_priority("u=8"), 3, false));
  CHECK(is(parse_priority("u=-1, i"), 3, true));
  CHECK(is(parse_priority("u=1.0"), 3, false));
  CHECK(is(parse_priority("u=\"1\""), 3, false));
  CHECK(is(parse_priority("i=1"), 3, false));
  CHECK(is(parse_priority("u=a"), 3, false));
  // A later invalid duplicate replaces an earlier valid one, then is ignored (4.2.2, then
  // RFC 9218 4: the default applies).
  CHECK(is(parse_priority("u=1, u=9"), 3, false));
}

TEST_CASE("priority: a malformed dictionary is ignored as a whole") {
  const priority keep{1, true};
  CHECK(is(parse_priority("u=2,", keep), 1, true));
  CHECK(is(parse_priority("u=2 i", keep), 1, true));
  CHECK(is(parse_priority("U=2", keep), 1, true));
  CHECK(is(parse_priority("u=\"open", keep), 1, true));
  CHECK(is(parse_priority("u=12345678901234567", keep), 1, true)); // over 15 digits
  CHECK(is(parse_priority(",", keep), 1, true));
  CHECK(is(parse_priority("u=1;", keep), 1, true));
}
