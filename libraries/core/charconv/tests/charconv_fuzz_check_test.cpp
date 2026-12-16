// `charconv_fuzz`'s oracle (`fuzz/charconv_fuzz_grammar.hpp`) on hand-picked texts: the
// fuzzer can only find a scanner that accepts a wrong text if this grammar refuses it.
#include "../fuzz/charconv_fuzz_grammar.hpp"
#include <string_view>
#include <vtr/testing/testing.hpp>

using vtr::charconv::error;
using vtr::charconv::fuzz::double_grammar;
using vtr::charconv::fuzz::integer_grammar;
using vtr::charconv::fuzz::integer_refusal;

TEST_CASE("fuzz oracle: the double grammar accepts each form of a number") {
  for (const std::string_view text : {"0", "-0", "12", "1.", ".5", "-.5", "1.25", "1e5", "1E5",
                                      "1e+5", "1e-5", "-1.5e-300", "00012.3400e0012"})
    CHECK(double_grammar(text));
}

TEST_CASE("fuzz oracle: the double grammar refuses a text with no digit before the exponent") {
  for (const std::string_view text : {"", "-", ".", "-.", "e5", ".e5", "-e5"})
    CHECK(!double_grammar(text));
}

TEST_CASE("fuzz oracle: the double grammar refuses an exponent with no digits") {
  for (const std::string_view text : {"1e", "1e+", "1e-", "1.e", "1E-"})
    CHECK(!double_grammar(text));
}

TEST_CASE("fuzz oracle: the double grammar refuses a sign, word or byte it does not name") {
  for (const std::string_view text :
       {"+1", "--1", "1.2.3", "1e5e5", "1e5.0", " 1", "1 ", "inf", "nan", "0x1p3", "1,5", "1e++5"})
    CHECK(!double_grammar(text));
}

TEST_CASE("fuzz oracle: the integer grammar takes a sign only when the type has one") {
  CHECK(integer_grammar("-12", true));
  CHECK(!integer_grammar("-12", false));
  CHECK(integer_grammar("12", false));
  CHECK(integer_grammar("007", false));
}

TEST_CASE("fuzz oracle: the integer grammar refuses an empty text, a bare sign and a stray byte") {
  for (const std::string_view text : {"", "-", "+1", "1.0", "1e3", " 1", "1 ", "--1", "1-"}) {
    CHECK(!integer_grammar(text, true));
    CHECK(!integer_grammar(text, false));
  }
}

TEST_CASE("fuzz oracle: a refused integer in the grammar is out of range, any other invalid") {
  CHECK_EQ(integer_refusal("99999999999999999999", false), error::out_of_range);
  CHECK_EQ(integer_refusal("-1", true), error::out_of_range);
  CHECK_EQ(integer_refusal("-1", false), error::invalid);
  CHECK_EQ(integer_refusal("1x", true), error::invalid);
}
