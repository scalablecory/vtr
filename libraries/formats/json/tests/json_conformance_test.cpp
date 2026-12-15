// The reader against JSONTestSuite's categories (its y_, n_ and i_ files): each case here
// is written for this test from the suite's file name and idea, not copied from it. A y_
// text must read through to `token::end`; an n_ text must end in `token::error` with the
// error named; an i_ text (RFC 8259 lets a parser choose) gets the choice decision 0109
// records, named per case. The i_number cases (the reader accepts them all: the grammar
// holds) are in json_number_test, where the conversion decides.
#include <cstring>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vtr/json/number.hpp>
#include <vtr/json/reader.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr::json;
using namespace std::literals;

namespace {

struct outcome {
  bool accepted = false;
  error failure = error::unexpected_end; // meaningful when !accepted
};

// Reads `text` through, decoding every string and member name and converting every
// number to a double, as a consumer would. The text and each decoding buffer are heap
// copies of exactly their size, with no terminating NUL, so under ASan a read or write
// one byte past either is reported.
template <reader_options Options = reader_options{}>
outcome read_through(std::string_view source) {
  const std::unique_ptr<char[]> copy(new char[source.size()]);
  if (!source.empty())
    std::memcpy(copy.get(), source.data(), source.size());
  basic_reader<Options> r(std::string_view(copy.get(), source.size()));
  for (int steps = 0; steps < 1'000'000; ++steps) {
    const token t = r.next();
    if (t == token::end)
      return {true, {}};
    if (t == token::error)
      return {false, *r.failure()};
    if (t == token::key || t == token::string) {
      const std::unique_ptr<char[]> scratch(new char[r.text().size()]);
      CHECK(r.string_value(std::span<char>(scratch.get(), r.text().size())).has_value());
    }
    if (t == token::number)
      (void)to_double(r.text());
  }
  CHECK(false); // a reader that never ends
  return {};
}

struct refused_case {
  const char* name;
  std::string_view text;
  error expected;
};

bool check_refused(const refused_case& c) {
  const outcome o = read_through(c.text);
  if (!o.accepted && o.failure == c.expected)
    return true;
  CHECK_EQ(std::string(c.name), std::string(o.accepted ? "accepted" : describe(o.failure)));
  return false;
}

} // namespace

TEST_CASE("json conformance: y_ texts are read through to the end") {
  constexpr std::string_view accepted[] = {
      "[[]   ]"sv,                                 // y_array_arraysWithSpaces
      "[\"\"]"sv,                                  // y_array_empty-string
      "[]"sv,                                      // y_array_empty
      "[\"a\"]"sv,                                 // y_array_ending_with_newline
      "[false]"sv,                                 // y_array_false
      "[null, 1, \"1\", {}]"sv,                    // y_array_heterogeneous
      "[null]"sv,                                  // y_array_null
      "[1\n]"sv,                                   // y_array_with_1_and_newline
      " [1]"sv,                                    // y_array_with_leading_space
      "[1,null,null,null,2]"sv,                    // y_array_with_several_null
      "[2] "sv,                                    // y_array_with_trailing_space
      "[123e65]"sv,                                // y_number
      "[0e+1]"sv,                                  // y_number_0e+1
      "[0e1]"sv,                                   // y_number_0e1
      "[ 4]"sv,                                    // y_number_after_space
      "[-0.0000000000000000000000000000000001]"sv, // y_number_double_close_to_zero
      "[20e1]"sv,                                  // y_number_int_with_exp
      "[-0]"sv,                                    // y_number_minus_zero
      "[-123]"sv,                                  // y_number_negative_int
      "[-1]"sv,                                    // y_number_negative_one
      "[1E22]"sv,                                  // y_number_real_capital_e
      "[1E-2]"sv,                                  // y_number_real_capital_e_neg_exp
      "[1E+2]"sv,                                  // y_number_real_capital_e_pos_exp
      "[123.456e78]"sv,                            // y_number_real_fraction_exponent
      "[1e-2]"sv,                                  // y_number_real_neg_exp
      "[1e+2]"sv,                                  // y_number_real_pos_exponent
      "[123.456789]"sv,                            // y_number_simple_real
      "{\"asd\":\"sdf\", \"dfg\":\"fgh\"}"sv,      // y_object
      "{\"a\":\"b\",\"a\":\"c\"}"sv,               // y_object_duplicated_key
      "{}"sv,                                      // y_object_empty
      "{\"\":0}"sv,                                // y_object_empty_key
      "{\"foo\\u0000bar\": 42}"sv,                 // y_object_escaped_null_in_key
      "{ \"min\": -1.0e+28, \"max\": 1.0e+28 }"sv, // y_object_extreme_numbers
      "{\"a\":[]}"sv,                              // y_object_simple
      "{\"title\":\"\\u041f\\u043e\\u043b\\u0442\\u043e\\u0440\\u0430\" }"sv, // y_object_string_unicode
      "{\n\"a\": \"b\"\n}"sv,                 // y_object_with_newlines
      "[\"\\u0060\\u012a\\u12AB\"]"sv,        // y_string_1_2_3_bytes_UTF-8_sequences
      "[\"\\uD801\\udc37\"]"sv,               // y_string_accepted_surrogate_pair
      "[\"\\ud83d\\ude39\\ud83d\\udc8d\"]"sv, // y_string_accepted_surrogate_pairs
      "[\"\\\"\\\\\\/\\b\\f\\n\\r\\t\"]"sv,   // y_string_allowed_escapes
      "[\"\\\\u0000\"]"sv,                    // y_string_backslash_and_u_escaped_zero
      "[\"a/*b*/c/*d//e\"]"sv,                // y_string_comments
      "[\"\\u0012\"]"sv,                      // y_string_escaped_control_character
      "[\"\\uFFFF\"]"sv,                      // y_string_escaped_noncharacter
      "[\"\\uDBFF\\uDFFF\"]"sv,               // y_string_last_surrogates_1_and_2
      "[\"\xf4\x8f\xbf\xbf\"]"sv,             // y_string_nonCharacterInUTF-8_U+10FFFF
      "[\"\xef\xbf\xbf\"]"sv,                 // y_string_nonCharacterInUTF-8_U+FFFF
      "[\"\\u0000\"]"sv,                      // y_string_null_escape
      "[\"\xcf\x80\"]"sv,                     // y_string_pi
      "[\"\xf0\x9b\xbf\xbf\"]"sv,             // y_string_reservedCharacterInUTF-8_U+1BFFF
      "\" \""sv,                              // y_string_space
      "[\"\\uD834\\uDd1e\"]"sv,               // y_string_surrogates_U+1D11E_MUSICAL_SYMBOL_G_CLEF
      "[\"\xe2\x80\xa8\"]"sv,                 // y_string_u+2028_line_sep
      "[\"\xe2\x80\xa9\"]"sv,                 // y_string_u+2029_par_sep
      "[\"\\u0061\\u30af\\u30EA\\u30b9\"]"sv, // y_string_uEscape
      "[\"\x7f\"]"sv,                         // y_string_unescaped_char_delete
      "[\"\\u005C\"]"sv,                      // y_string_unicodeEscapedBackslash
      "[\"\\uDBFF\\uDFFE\"]"sv,               // y_string_unicode_U+10FFFE_nonchar
      "[\"\\uFDD0\"]"sv,                      // y_string_unicode_U+FDD0_nonchar
      "[\"\\u0022\"]"sv,                      // y_string_unicode_escaped_double_quote
      "[\"\xe2\x82\xac\xf0\x9d\x84\x9e\"]"sv, // y_string_utf8
      "false"sv,                              // y_structure_lonely_false
      "42"sv,                                 // y_structure_lonely_int
      "-0.1"sv,                               // y_structure_lonely_negative_real
      "null"sv,                               // y_structure_lonely_null
      "\"asd\""sv,                            // y_structure_lonely_string
      "true"sv,                               // y_structure_lonely_true
      "\"\""sv,                               // y_structure_string_empty
      "[\"a\"]\n"sv,                          // y_structure_trailing_newline
      "[true]"sv,                             // y_structure_true_in_array
      " [] "sv,                               // y_structure_whitespace_array
      "\t\r\n [ \t\r\n1 \t\r\n] \t\r\n"sv,    // the four whitespace characters (RFC 8259 2)
  };
  for (const std::string_view text : accepted) {
    const outcome o = read_through(text);
    if (!o.accepted)
      CHECK_EQ(std::string(text), std::string(describe(o.failure)));
  }
}

TEST_CASE("json conformance: n_ array, literal and number texts are refused with their error") {
  const refused_case refused[] = {
      {"n_array_1_true_without_comma", "[1 true]"sv, error::unexpected_character},
      {"n_array_a_invalid_utf8", "[a\xe5]"sv, error::unexpected_character},
      {"n_array_colon_instead_of_comma", "[\"\": 1]"sv, error::unexpected_character},
      {"n_array_comma_after_close", "[\"\"],"sv, error::trailing_content},
      {"n_array_comma_and_number", "[,1]"sv, error::unexpected_character},
      {"n_array_double_comma", "[1,,2]"sv, error::unexpected_character},
      {"n_array_extra_close", "[\"x\"]]"sv, error::trailing_content},
      {"n_array_extra_comma", "[\"\",]"sv, error::unexpected_character},
      {"n_array_incomplete", "[\"x\""sv, error::unexpected_end},
      {"n_array_inner_array_no_comma", "[3[4]]"sv, error::unexpected_character},
      {"n_array_invalid_utf8", "[\xff]"sv, error::unexpected_character},
      {"n_array_items_separated_by_semicolon", "[1:2]"sv, error::unexpected_character},
      {"n_array_just_comma", "[,]"sv, error::unexpected_character},
      {"n_array_just_minus", "[-]"sv, error::invalid_number},
      {"n_array_newlines_unclosed", "[\"a\",\n4\n,1,"sv, error::unexpected_end},
      {"n_array_number_and_comma", "[1,]"sv, error::unexpected_character},
      {"n_array_spaces_vertical_tab_formfeed", "[\"\va\"\\f]"sv, error::control_character},
      {"n_array_star_inside", "[*]"sv, error::unexpected_character},
      {"n_array_unclosed_trailing_comma", "[1,"sv, error::unexpected_end},
      {"n_array_unclosed_with_object_inside", "[{}"sv, error::unexpected_end},
      {"n_incomplete_false", "[fals]"sv, error::unexpected_character},
      {"n_incomplete_null", "[nul]"sv, error::unexpected_character},
      {"n_incomplete_true", "[tru]"sv, error::unexpected_character},
      {"n_multidigit_number_then_00", "123\0"sv, error::trailing_content},
      {"n_number_++", "[++1234]"sv, error::unexpected_character},
      {"n_number_+1", "[+1]"sv, error::unexpected_character},
      {"n_number_-01", "[-01]"sv, error::invalid_number},
      {"n_number_-1.0.", "[-1.0.]"sv, error::unexpected_character},
      {"n_number_-2.", "[-2.]"sv, error::invalid_number},
      {"n_number_-NaN", "[-NaN]"sv, error::invalid_number},
      {"n_number_.-1", "[.-1]"sv, error::unexpected_character},
      {"n_number_0.3e+", "[0.3e+]"sv, error::invalid_number},
      {"n_number_0.e1", "[0.e1]"sv, error::invalid_number},
      {"n_number_0_capital_E", "[0E]"sv, error::invalid_number},
      {"n_number_1.0e-", "[1.0e-]"sv, error::invalid_number},
      {"n_number_1_000", "[1 000.0]"sv, error::unexpected_character},
      {"n_number_1eE2", "[1eE2]"sv, error::invalid_number},
      {"n_number_2.e+3", "[2.e+3]"sv, error::invalid_number},
      {"n_number_Inf", "[Inf]"sv, error::unexpected_character},
      {"n_number_NaN", "[NaN]"sv, error::unexpected_character},
      {"n_number_U+FF11_fullwidth_digit_one", "[\xef\xbc\x91]"sv, error::unexpected_character},
      {"n_number_expression", "[1+2]"sv, error::unexpected_character},
      {"n_number_hex_2_digits", "[0x42]"sv, error::unexpected_character},
      {"n_number_infinity", "[Infinity]"sv, error::unexpected_character},
      {"n_number_invalid+-", "[0e+-1]"sv, error::invalid_number},
      {"n_number_invalid-negative-real", "[-123.123foo]"sv, error::unexpected_character},
      {"n_number_minus_infinity", "[-Infinity]"sv, error::invalid_number},
      {"n_number_minus_space_1", "[- 1]"sv, error::invalid_number},
      {"n_number_neg_int_starting_with_zero", "[-012]"sv, error::invalid_number},
      {"n_number_neg_real_without_int_part", "[-.123]"sv, error::invalid_number},
      {"n_number_real_garbage_after_e", "[1ea]"sv, error::invalid_number},
      {"n_number_real_with_invalid_utf8_after_e", "[1e\xe5]"sv, error::invalid_number},
      {"n_number_real_without_fractional_part", "[1.]"sv, error::invalid_number},
      {"n_number_starting_with_dot", "[.123]"sv, error::unexpected_character},
      {"n_number_with_alpha_char", "[1.8011670033376514H-308]"sv, error::unexpected_character},
      {"n_number_with_leading_zero", "[012]"sv, error::invalid_number},
  };
  int failed = 0;
  for (const refused_case& c : refused)
    failed += check_refused(c) ? 0 : 1;
  CHECK_EQ(failed, 0);
}

TEST_CASE("json conformance: n_ object and string texts are refused with their error") {
  const refused_case refused[] = {
      {"n_object_bad_value", "[\"x\", truth]"sv, error::unexpected_character},
      {"n_object_bracket_key", "{[: \"x\"}\n"sv, error::unexpected_character},
      {"n_object_comma_instead_of_colon", "{\"x\", null}"sv, error::unexpected_character},
      {"n_object_double_colon", "{\"x\"::\"b\"}"sv, error::unexpected_character},
      {"n_object_garbage_at_end", "{\"a\":\"a\" 123}"sv, error::unexpected_character},
      {"n_object_key_with_single_quotes", "{key: 'value'}"sv, error::unexpected_character},
      {"n_object_lone_continuation_byte_in_key_and_trailing_comma", "{\"\xb9\":\"0\",}"sv,
       error::invalid_utf8},
      {"n_object_missing_colon", "{\"a\" b}"sv, error::unexpected_character},
      {"n_object_missing_key", "{:\"b\"}"sv, error::unexpected_character},
      {"n_object_missing_value", "{\"a\":"sv, error::unexpected_end},
      {"n_object_no-colon", "{\"a\""sv, error::unexpected_end},
      {"n_object_non_string_key", "{1:1}"sv, error::unexpected_character},
      {"n_object_repeated_null_null", "{null:null,null:null}"sv, error::unexpected_character},
      {"n_object_single_quote", "{'a':0}"sv, error::unexpected_character},
      {"n_object_trailing_comma", "{\"id\":0,}"sv, error::unexpected_character},
      {"n_object_trailing_comment", "{\"a\":\"b\"}/**/"sv, error::trailing_content},
      {"n_object_two_commas_in_a_row", "{\"a\":\"b\",,\"c\":\"d\"}"sv, error::unexpected_character},
      {"n_object_unterminated-value", "{\"a\":\"a"sv, error::unexpected_end},
      {"n_object_with_single_string", "{ \"foo\" : \"bar\", \"a\" }"sv,
       error::unexpected_character},
      {"n_string_1_surrogate_then_escape", "[\"\\uD800\\\"]"sv, error::unpaired_surrogate},
      {"n_string_1_surrogate_then_escape_u", "[\"\\uD800\\u\"]"sv, error::invalid_escape},
      {"n_string_1_surrogate_then_escape_u1x", "[\"\\uD800\\u1x\"]"sv, error::invalid_escape},
      {"n_string_backslash_00", "[\"\\\0\"]"sv, error::invalid_escape},
      {"n_string_escape_x", "[\"\\x00\"]"sv, error::invalid_escape},
      {"n_string_escaped_backslash_bad", "[\"\\\\\\\"]"sv, error::unexpected_end},
      {"n_string_escaped_ctrl_char_tab", "[\"\\\t\"]"sv, error::invalid_escape},
      {"n_string_incomplete_escaped_character", "[\"\\u00A\"]"sv, error::invalid_escape},
      {"n_string_incomplete_surrogate", "[\"\\uD834\\uDd\"]"sv, error::invalid_escape},
      {"n_string_incomplete_surrogate_escape_invalid", "[\"\\uD800\\uD800\\x\"]"sv,
       error::unpaired_surrogate},
      {"n_string_invalid-utf-8-in-escape", "[\"\\u\xe5\"]"sv, error::invalid_escape},
      {"n_string_invalid_backslash_esc", "[\"\\a\"]"sv, error::invalid_escape},
      {"n_string_invalid_unicode_escape", "[\"\\uqqqq\"]"sv, error::invalid_escape},
      {"n_string_leading_uescaped_thinspace", "[\\u0020\"asd\"]"sv, error::unexpected_character},
      {"n_string_single_doublequote", "\""sv, error::unexpected_end},
      {"n_string_single_quote", "['single quote']"sv, error::unexpected_character},
      {"n_string_start_escape_unclosed", "[\"\\"sv, error::unexpected_end},
      {"n_string_unescaped_ctrl_char", "[\"a\0a\"]"sv, error::control_character},
      {"n_string_unescaped_newline", "[\"new\nline\"]"sv, error::control_character},
      {"n_string_unescaped_tab", "[\"\t\"]"sv, error::control_character},
      {"n_string_unicode_CapitalU", "\"\\UA66D\""sv, error::invalid_escape},
      {"n_string_with_trailing_garbage", "\"\"x"sv, error::trailing_content},
  };
  int failed = 0;
  for (const refused_case& c : refused)
    failed += check_refused(c) ? 0 : 1;
  CHECK_EQ(failed, 0);
}

TEST_CASE("json conformance: n_ structure texts are refused with their error") {
  const refused_case refused[] = {
      {"n_structure_U+2060_word_joined", "[\xe2\x81\xa0]"sv, error::unexpected_character},
      {"n_structure_UTF8_BOM_no_data", "\xef\xbb\xbf"sv, error::unexpected_character},
      {"n_structure_angle_bracket_null", "[<null>]"sv, error::unexpected_character},
      {"n_structure_array_trailing_garbage", "[1]x"sv, error::trailing_content},
      {"n_structure_array_with_unclosed_string", "[\"asd]"sv, error::unexpected_end},
      {"n_structure_capitalized_True", "[True]"sv, error::unexpected_character},
      {"n_structure_close_unopened_array", "1]"sv, error::trailing_content},
      {"n_structure_comma_instead_of_closing_brace", "{\"x\": true,"sv, error::unexpected_end},
      {"n_structure_double_array", "[][]"sv, error::trailing_content},
      {"n_structure_end_array", "]"sv, error::unexpected_character},
      {"n_structure_incomplete_UTF8_BOM", "\xef\xbb{}"sv, error::unexpected_character},
      {"n_structure_lone-invalid-utf-8", "\xe5"sv, error::unexpected_character},
      {"n_structure_lone-open-bracket", "["sv, error::unexpected_end},
      {"n_structure_no_data", ""sv, error::unexpected_end},
      {"n_structure_null-byte-outside-string", "[\0]"sv, error::unexpected_character},
      {"n_structure_number_with_trailing_garbage", "2@"sv, error::trailing_content},
      {"n_structure_object_followed_by_closing_object", "{}}"sv, error::trailing_content},
      {"n_structure_object_with_comment", "{\"a\":/*comment*/\"b\"}"sv,
       error::unexpected_character},
      {"n_structure_object_with_trailing_garbage", "{\"a\": true} \"x\""sv,
       error::trailing_content},
      {"n_structure_open_array_open_object", "[{"sv, error::unexpected_end},
      {"n_structure_open_object_close_array", "{]"sv, error::unexpected_character},
      {"n_structure_open_object_open_array", "{["sv, error::unexpected_character},
      {"n_structure_open_open", "[\"\\{[\"\\{[\"\\{[\"\\{"sv, error::invalid_escape},
      {"n_structure_single_space", " "sv, error::unexpected_end},
      {"n_structure_single_star", "*"sv, error::unexpected_character},
      {"n_structure_trailing_#", "{\"a\":\"b\"}#{}"sv, error::trailing_content},
      {"n_structure_uescaped_LF_before_string", "[\\u000A\"\"]"sv, error::unexpected_character},
      {"n_structure_unclosed_array_partial_null", "[ false, nul"sv, error::unexpected_end},
      {"n_structure_unclosed_array_unfinished_true", "[ false, tru"sv, error::unexpected_end},
      {"n_structure_unclosed_object", "{\"asd\":\"asd\""sv, error::unexpected_end},
      {"n_structure_whitespace_formfeed", "[\f]"sv, error::unexpected_character},
  };
  int failed = 0;
  for (const refused_case& c : refused)
    failed += check_refused(c) ? 0 : 1;
  CHECK_EQ(failed, 0);
  // n_structure_100000_opening_arrays: refused at the depth limit, not by running out of
  // stack (the reader does not recurse).
  CHECK_EQ(read_through(std::string(100'000, '[')).failure, error::too_deep);
}

TEST_CASE("json conformance: i_ texts get the choices decision 0109 records") {
  // Strings that cannot be decoded to well-formed UTF-8 are refused: unpaired surrogates
  // in escapes (RFC 8259 8.2 leaves them unpredictable) and ill-formed UTF-8 (8.1).
  const refused_case refused[] = {
      {"i_object_key_lone_2nd_surrogate", "{\"\\uDFAA\":0}"sv, error::unpaired_surrogate},
      {"i_string_1st_surrogate_but_2nd_missing", "[\"\\uDADA\"]"sv, error::unpaired_surrogate},
      {"i_string_1st_valid_surrogate_2nd_invalid", "[\"\\uD888\\u1234\"]"sv,
       error::unpaired_surrogate},
      {"i_string_incomplete_surrogate_and_escape_valid", "[\"\\uD800\\n\"]"sv,
       error::unpaired_surrogate},
      {"i_string_incomplete_surrogate_pair", "[\"\\uDd1ea\"]"sv, error::unpaired_surrogate},
      {"i_string_incomplete_surrogates_escape_valid", "[\"\\uD800\\uD800\\n\"]"sv,
       error::unpaired_surrogate},
      {"i_string_invalid_lonely_surrogate", "[\"\\ud800\"]"sv, error::unpaired_surrogate},
      {"i_string_invalid_surrogate", "[\"\\ud800abc\"]"sv, error::unpaired_surrogate},
      {"i_string_inverted_surrogates_U+1D11E", "[\"\\uDd1e\\uD834\"]"sv, error::unpaired_surrogate},
      {"i_string_lone_second_surrogate", "[\"\\uDFAA\"]"sv, error::unpaired_surrogate},
      {"i_string_UTF-8_invalid_sequence", "[\"\xe6\x97\xa5\xd1\x88\xfa\"]"sv, error::invalid_utf8},
      {"i_string_UTF8_surrogate_U+D800", "[\"\xed\xa0\x80\"]"sv, error::invalid_utf8},
      {"i_string_invalid_utf-8", "[\"\xff\"]"sv, error::invalid_utf8},
      {"i_string_iso_latin_1", "[\"\xe9\"]"sv, error::invalid_utf8},
      {"i_string_lone_utf8_continuation_byte", "[\"\x81\"]"sv, error::invalid_utf8},
      {"i_string_not_in_unicode_range", "[\"\xf4\xbf\xbf\xbf\"]"sv, error::invalid_utf8},
      {"i_string_overlong_sequence_2_bytes", "[\"\xc0\xaf\"]"sv, error::invalid_utf8},
      {"i_string_overlong_sequence_6_bytes", "[\"\xfc\x83\xbf\xbf\xbf\xbf\"]"sv,
       error::invalid_utf8},
      {"i_string_truncated-utf-8", "[\"\xe0\xff\"]"sv, error::invalid_utf8},
      // Not UTF-8 at all, and a byte order mark (RFC 8259 8.1: a parser MAY ignore one;
      // this one does not, as a networked text must not carry one).
      {"i_string_UTF-16LE_with_BOM", "\xff\xfe[\0\"\0"sv, error::unexpected_character},
      {"i_string_utf16BE_no_BOM", "\0[\0\""sv, error::unexpected_character},
      {"i_string_utf16LE_no_BOM", "[\0\"\0"sv, error::unexpected_character},
      {"i_structure_UTF-8_BOM_empty_object", "\xef\xbb\xbf{}"sv, error::unexpected_character},
  };
  int failed = 0;
  for (const refused_case& c : refused)
    failed += check_refused(c) ? 0 : 1;
  CHECK_EQ(failed, 0);
  // i_structure_500_nested_arrays: over the default limit of 64, within a reader built
  // for 512.
  const std::string nested = std::string(500, '[') + std::string(500, ']');
  CHECK_EQ(read_through(nested).failure, error::too_deep);
  CHECK(read_through<reader_options{.max_depth = 512}>(nested).accepted);
}
