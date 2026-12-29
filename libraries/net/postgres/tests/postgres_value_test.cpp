// Values on their way there and back (value.hpp), and columns that become members (row_type.hpp).
#include "server_bytes.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vtr/postgres/row_type.hpp>
#include <vtr/postgres/value.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/timebase/timescale.hpp>

using namespace vtr;
using namespace std::string_literals;
using std::string_view_literals::operator""sv;
using postgres::detail::check_row;
using postgres::detail::column_place;
using postgres::detail::match;
using postgres::detail::mismatch;
using postgres::detail::receivable;
using postgres::detail::row_as;
using postgres::detail::row_check;
using postgres::detail::sendable;
using postgres::detail::wanted_by;
using postgres::detail::wire;
using timebase::utc_time;

namespace {
template <class T>
std::string sent(const T& value) {
  std::array<std::byte, 256> room;
  postgres::message_writer out(room);
  wire<T>::put(out, value);
  CHECK_EQ(out.size(), wire<T>::size(value));
  return {reinterpret_cast<const char*>(room.data()), out.size()};
}
std::span<const std::byte> bytes(const std::string& text) {
  return std::as_bytes(std::span(text.data(), text.size()));
}
utc_time there_and_back(const utc_time& time) {
  const std::string there = sent(time);
  CHECK(wire<utc_time>::fits(bytes(there)));
  return wire<utc_time>::get(bytes(there));
}

struct product {
  std::int64_t id;
  std::string_view name;
  std::optional<std::int32_t> stock;
};
constexpr std::size_t products = wanted_by<product>.size();
std::optional<mismatch> fits_product(std::span<const std::byte> description,
                                     std::array<column_place, products>& places) {
  return match(description, wanted_by<product>, places);
}
std::optional<mismatch> fits_product(std::span<const std::byte> description) {
  std::array<column_place, products> places{};
  return fits_product(description, places);
}
} // namespace

TEST_CASE("postgres: values go in the server's binary forms, a text as it is") {
  CHECK_EQ(sent(true), "\x01"s);
  CHECK_EQ(sent(std::int16_t{-2}), "\xff\xfe"s);
  CHECK_EQ(sent(258), "\0\0\1\2"s);
  CHECK_EQ(sent(std::int64_t{-1}), std::string(8, '\xff'));
  CHECK_EQ(sent(1.0), "\x3f\xf0\0\0\0\0\0\0"s);
  CHECK_EQ(sent(1.0f), "\x3f\x80\0\0"s);
  CHECK_EQ(sent("abc"sv), "abc"s);
  CHECK_EQ(sent(std::optional<int>{}), ""s);
  CHECK_EQ(sent(std::optional(1)), "\0\0\0\1"s);
  CHECK_EQ(wire<long long>::number, 20u);
  CHECK_EQ(wire<long>::number, sizeof(long) == 8 ? 20u : 23u);
  CHECK_EQ(wire<short>::number, 21u);
  CHECK_EQ(wire<std::string_view>::number, 0u);
  static_assert(!sendable<unsigned> && !sendable<char> && !sendable<std::uint64_t>);
  static_assert(!receivable<unsigned> && !receivable<const char*> && !receivable<std::string>);
  static_assert(sendable<std::span<const int>> && !receivable<std::span<const int>>);
}

TEST_CASE("postgres: a list goes as one array that counts from 1") {
  const std::array numbers{1, 2};
  CHECK_EQ(sent(std::span<const int>(numbers)), "\0\0\0\1"
                                                "\0\0\0\0"
                                                "\0\0\0\x17"
                                                "\0\0\0\2"
                                                "\0\0\0\1"
                                                "\0\0\0\4\0\0\0\1"
                                                "\0\0\0\4\0\0\0\2"s);
  CHECK_EQ(wire<std::span<const int>>::number, 1007u);
  CHECK_EQ(sent(std::span<const std::int64_t>()), "\0\0\0\0\0\0\0\0\0\0\0\x14"s);
  const std::array texts{"a"sv, ""sv};
  CHECK_EQ(sent(std::span<const std::string_view>(texts)), "\0\0\0\1"
                                                           "\0\0\0\0"
                                                           "\0\0\0\x19"
                                                           "\0\0\0\2"
                                                           "\0\0\0\1"
                                                           "\0\0\0\1a"
                                                           "\0\0\0\0"s);
  // A NULL among them is a length of -1, not an empty value.
  const std::array<std::optional<int>, 2> some{std::nullopt, 7};
  CHECK_EQ(sent(std::span<const std::optional<int>>(some)), "\0\0\0\1"
                                                            "\0\0\0\1"
                                                            "\0\0\0\x17"
                                                            "\0\0\0\2"
                                                            "\0\0\0\1"
                                                            "\xff\xff\xff\xff"
                                                            "\0\0\0\4\0\0\0\7"s);
  const std::array<std::optional<std::string_view>, 1> no_text{};
  CHECK_EQ(sent(std::span<const std::optional<std::string_view>>(no_text)), "\0\0\0\1"
                                                                            "\0\0\0\1"
                                                                            "\0\0\0\x19"
                                                                            "\0\0\0\1"
                                                                            "\0\0\0\1"
                                                                            "\xff\xff\xff\xff"s);
}

TEST_CASE("postgres: a time goes as microseconds since 2000, and comes back the same") {
  CHECK_EQ(sent(utc_time{946'684'800, 0, false}), std::string(8, '\0'));
  CHECK_EQ(sent(utc_time{946'684'801, std::uint64_t{1} << 63, false}), server::whole(1'500'000, 8));
  // Before 2000, and before 1970: the fraction still counts upward.
  CHECK_EQ(sent(utc_time{946'684'799, std::uint64_t{1} << 63, false}),
           server::whole(static_cast<std::uint64_t>(-500'000), 8));
  for (const std::int64_t micros : {0, 1, 999'999, -1, -999'999, -1'000'001, 123'456'789}) {
    const std::string value = server::whole(static_cast<std::uint64_t>(micros), 8);
    CHECK_EQ(sent(wire<utc_time>::get(bytes(value))), value);
  }
  CHECK_EQ(there_and_back({-1, 0, false}).posix, -1);
  // Further than the server's 64 bits: no wrap to a time that is near.
  CHECK(there_and_back({std::numeric_limits<std::int64_t>::max(), 0, false}).posix >
        std::int64_t{9'000'000'000'000});
  CHECK(there_and_back({std::numeric_limits<std::int64_t>::min(), 0, false}).posix <
        -std::int64_t{9'000'000'000'000});
  CHECK(!wire<utc_time>::fits(bytes(server::whole(0x7fff'ffff'ffff'ffff, 8))));
  CHECK(!wire<utc_time>::fits(bytes(server::whole(0x8000'0000'0000'0000, 8))));
}

TEST_CASE("postgres: a smaller number fits a larger member, and never the other way") {
  CHECK(wire<std::int64_t>::comes_from(21));
  CHECK(wire<std::int64_t>::comes_from(23));
  CHECK(!wire<std::int32_t>::comes_from(20));
  CHECK(!wire<std::int16_t>::comes_from(23));
  CHECK(!wire<std::int64_t>::comes_from(1700)); // numeric, as sum() of bigint gives
  CHECK(!wire<float>::comes_from(701));
  CHECK(wire<double>::comes_from(700));
  CHECK_EQ(wire<std::int64_t>::get(bytes("\xff\xfe"s)), -2);
  CHECK_EQ(wire<std::int64_t>::get(bytes("\xff\xff\xff\xfe"s)), -2);
  CHECK_EQ(wire<double>::get(bytes("\x3f\x80\0\0"s)), 1.0);
  CHECK(!wire<std::int32_t>::fits(bytes(std::string(8, '\0'))));
  CHECK(!wire<std::int64_t>::fits(bytes(std::string(3, '\0'))));
  CHECK(wire<std::string_view>::comes_from(3802));
  CHECK(!wire<std::string_view>::comes_from(2950)); // uuid: its text has to be asked for
  CHECK(!wire<std::string_view>::comes_from(1082)); // date
}

TEST_CASE("postgres: columns find their members by name, in any order") {
  std::array<column_place, products> places{};
  CHECK(!fits_product(server::row_description({{"stock", 23}, {"id", 23}, {"name", 25}}), places));
  const auto row = server::data_row({std::nullopt, server::whole(7, 4), "lamp"});
  REQUIRE(check_row(row, wanted_by<product>, places).what == row_check::good);
  const auto lamp = row_as<product>(row, places);
  CHECK_EQ(lamp.id, 7);
  CHECK_EQ(lamp.name, "lamp"sv);
  CHECK(!lamp.stock);
  // In place, not copied.
  const std::span<const std::byte> whole = row;
  CHECK(lamp.name.data() == reinterpret_cast<const char*>(whole.data() + whole.size() - 4));
}

TEST_CASE("postgres: columns that do not fit say which, and why") {
  using what = mismatch::what;
  const auto missing = fits_product(server::row_description({{"id", 20}, {"name", 25}}));
  REQUIRE(missing.has_value());
  CHECK(missing->why == what::no_column);
  CHECK_EQ(missing->member, "stock"sv);
  const auto extra_columns =
      server::row_description({{"id", 20}, {"name", 25}, {"stock", 23}, {"price", 23}});
  const auto extra = fits_product(extra_columns);
  REQUIRE(extra.has_value());
  CHECK(extra->why == what::no_member);
  CHECK_EQ(extra->column, "price"sv);
  CHECK(fits_product(server::row_description({{"id", 20}, {"id", 20}, {"name", 25}}))->why ==
        what::twice);
  const auto narrow = fits_product(server::row_description({{"id", 1700}}));
  REQUIRE(narrow.has_value());
  CHECK(narrow->why == what::type);
  CHECK_EQ(narrow->type, 1700u);
  CHECK_EQ(std::string_view(narrow->wants), "an integer of 64 bits (bigint)"sv);
  auto cut = server::row_description({{"id", 20}});
  cut.bytes.pop_back();
  CHECK(fits_product(cut)->why == what::broken_message);

  std::array<column_place, 1> one{};
  CHECK(!match(server::row_description({{"count", 20}}), wanted_by<std::int64_t>, one));
  CHECK_EQ(row_as<std::int64_t>(server::data_row({server::whole(9, 8)}), one), 9);
  CHECK(match(server::row_description({{"a", 20}, {"b", 20}}), wanted_by<std::int64_t>, one)->why ==
        what::number);
  CHECK(match(server::row_description({}), wanted_by<std::int64_t>, one)->why == what::number);
}

TEST_CASE("postgres: a row is looked at before anybody takes it apart") {
  std::array<column_place, products> places{};
  REQUIRE(
      !fits_product(server::row_description({{"id", 20}, {"name", 3802}, {"stock", 23}}), places));
  const auto check = [&](std::initializer_list<std::optional<std::string>> values) {
    return check_row(server::data_row(values), wanted_by<product>, places).what;
  };
  const std::string id = server::whole(1, 8);
  CHECK(check({id, "\x01{}"s, std::nullopt}) == row_check::good);
  CHECK(check({std::nullopt, "\x01{}"s, std::nullopt}) == row_check::null_value);
  CHECK(check({id, "\x02{}"s, std::nullopt}) == row_check::broken_message);
  CHECK(check({id, ""s, std::nullopt}) == row_check::broken_message);
  CHECK(check({id, "\x01{}"s}) == row_check::broken_message);
  CHECK(check({id.substr(1), "\x01{}"s, std::nullopt}) == row_check::wrong_value);
  auto longer = server::data_row({id, "\x01{}"s, std::nullopt});
  CHECK_EQ(row_as<product>(longer, places).name, "{}"sv);
  longer.number(0, 1);
  CHECK(check_row(longer, wanted_by<product>, places).what == row_check::broken_message);
}

TEST_CASE("postgres: a mismatch says in one line what to change") {
  using what = mismatch::what;
  std::array<char, 300> room;
  const auto said = [&](const mismatch& one) {
    return std::string(postgres::detail::explain(one, room));
  };
  CHECK_EQ(said({what::no_member, "price", {}, nullptr, 0}),
           "the struct has no member for the column \"price\"");
  CHECK_EQ(said({what::no_column, {}, "price", nullptr, 0}),
           "there is no column for the member \"price\"");
  CHECK_EQ(said({what::type, "sum", {}, "an integer of 64 bits (bigint)", 1700}),
           "the column \"sum\" is numeric, as sum() of bigint gives, and the program takes it as "
           "an integer of 64 bits (bigint): write ::bigint, ::double precision or ::text behind it "
           "in the statement");
  CHECK_EQ(said({what::type, "id", "id", "an integer of 32 bits (integer)", 20}),
           "the column \"id\" is bigint, and the member \"id\" is an integer of 32 bits "
           "(integer)");
  CHECK_EQ(said({what::type, "at", "at", "a text", 4711}),
           "the column \"at\" is of the type with the number 4711 (see pg_type), and the member "
           "\"at\" is a text: write ::text behind it in the statement");
  CHECK_EQ(said({what::null_value, {}, "name", nullptr, 0}),
           "the column for the member \"name\" has no value (NULL): make it a std::optional");
  std::array<char, 10> small;
  CHECK_EQ(postgres::detail::explain({what::no_rows, {}, {}, nullptr, 0}, small), "the statem"sv);
}
