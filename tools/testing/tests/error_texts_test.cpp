// error_text_fault() (error_texts.hpp) on an enumeration whose texts are right, and on ones with
// one thing wrong each.
#include <cstdint>
#include <vtr/testing/error_texts.hpp>
#include <vtr/testing/testing.hpp>

namespace {

// `Third` is the text of the third value, `Outside` that of a value past the last.
template <const char* Third, const char* Outside>
struct demo {
  enum class error : std::uint8_t { one = 1, two, three };
  friend const char* describe(error why) noexcept {
    switch (why) {
    case error::one:
      return "the first";
    case error::two:
      return "the second";
    case error::three:
      return Third;
    }
    return Outside;
  }
};

constexpr char own[] = "the third", twice[] = "the first", empty[] = "", stop[] = "it ended.",
               lines[] = "two\nlines", unknown[] = "unknown error", other[] = "what?";

template <const char* Third, const char* Outside = unknown>
bool faulty() {
  using error = typename demo<Third, Outside>::error;
  return !vtr::testing::error_text_fault(error::one, error::three).empty();
}

} // namespace

TEST_CASE("error texts: a text of its own for each value, and one for none, is right") {
  CHECK(!faulty<own>());
}

TEST_CASE("error texts: a text that two values share is a fault") { CHECK(faulty<twice>()); }

TEST_CASE("error texts: a value without a text is a fault") {
  CHECK(faulty<empty>());
  CHECK(faulty<unknown>());
  CHECK((faulty<nullptr>()));
}

TEST_CASE("error texts: a full stop at the end and a second line are faults") {
  CHECK(faulty<stop>());
  CHECK(faulty<lines>());
}

TEST_CASE("error texts: a value outside that is not \"unknown error\" is a fault") {
  CHECK((faulty<own, other>()));
  CHECK((faulty<own, nullptr>()));
}
