#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vtr/postgres/message.hpp>
#include <vtr/postgres/row_type.hpp>

namespace vtr::postgres::detail {

std::optional<mismatch> match(std::span<const std::byte> description,
                              std::span<const wanted_column> wanted,
                              std::span<column_place> places) noexcept {
  using what = mismatch::what;
  columns_reader columns(description);
  const bool single = wanted[0].name.empty();
  if (single && columns.left() != 1)
    return mismatch{what::number, {}, {}, wanted[0].type, 0};
  std::uint32_t taken = 0; // a bit for each member
  std::size_t at = 0;
  while (columns.left() > 0) {
    const auto one = columns.next();
    if (!one || one->format != 0) // Describe says 0 before Bind has chosen
      return mismatch{what::broken_message, {}, {}, nullptr, 0};
    std::size_t member = 0;
    while (!single && member < wanted.size() && wanted[member].name != one->name)
      ++member;
    if (member == wanted.size())
      return mismatch{what::no_member, one->name, {}, nullptr, one->type};
    const auto& takes = wanted[member];
    if ((taken >> member & 1) != 0)
      return mismatch{what::twice, one->name, takes.name, nullptr, one->type};
    if (!takes.comes_from(one->type))
      return mismatch{what::type, one->name, takes.name, takes.type, one->type};
    taken |= std::uint32_t{1} << member;
    places[at++] = {static_cast<std::uint8_t>(member),
                    static_cast<std::uint8_t>(one->type == type_number::jsonb ? 1 : 0)};
  }
  if (!columns.ended())
    return mismatch{what::broken_message, {}, {}, nullptr, 0};
  for (std::size_t member = 0; member < wanted.size(); ++member)
    if ((taken >> member & 1) == 0)
      return mismatch{what::no_column, {}, wanted[member].name, wanted[member].type, 0};
  return std::nullopt;
}

namespace {

// The types that people meet and that no member takes, or not every one.
struct type_words {
  std::uint32_t number;
  std::string_view name;
  std::string_view advice = {}; // what to write behind the column in the statement
};
constexpr type_words known_types[] = {
    {type_number::boolean, "boolean"},
    {type_number::bytea, "bytea"},
    {type_number::int8, "bigint"},
    {type_number::int2, "smallint"},
    {type_number::int4, "integer"},
    {type_number::text, "text"},
    {type_number::varchar, "varchar"},
    {type_number::json, "json"},
    {type_number::jsonb, "jsonb"},
    {type_number::float4, "real"},
    {type_number::float8, "double precision"},
    {type_number::timestamptz, "timestamptz"},
    {1082, "date", "::text"},
    {1083, "time", "::text"},
    {1114, "timestamp, which has no time zone", " at time zone 'utc'"},
    {1186, "interval", "::text"},
    {1700, "numeric, as sum() of bigint gives", "::bigint, ::double precision or ::text"},
    {2950, "uuid", "::text"},
    {869, "inet", "::text"},
};

class sentence {
public:
  explicit sentence(std::span<char> room) noexcept : room_(room) {}
  sentence& operator<<(std::string_view part) noexcept {
    const std::size_t fits = std::min(part.size(), room_.size() - size_);
    std::copy_n(part.data(), fits, room_.data() + size_);
    size_ += fits;
    return *this;
  }
  sentence& operator<<(std::uint32_t number) noexcept {
    std::array<char, 10> digits;
    std::size_t at = digits.size();
    do {
      digits[--at] = static_cast<char>('0' + number % 10);
      number /= 10;
    } while (number != 0);
    return *this << std::string_view(digits.data() + at, digits.size() - at);
  }
  [[nodiscard]] std::string_view text() const noexcept { return {room_.data(), size_}; }

private:
  std::span<char> room_;
  std::size_t size_ = 0;
};

} // namespace

std::string_view explain(const mismatch& what, std::span<char> room) noexcept {
  using enum mismatch::what;
  sentence out(room);
  switch (what.why) {
  case no_member:
    out << "the struct has no member for the column \"" << what.column << "\"";
    break;
  case no_column:
    out << "there is no column for the member \"" << what.member << "\"";
    break;
  case twice:
    out << "two columns are called \"" << what.column << "\": name one of them with `as`";
    break;
  case type: {
    const type_words* known = nullptr;
    for (const type_words& one : known_types)
      if (one.number == what.type)
        known = &one;
    out << "the column \"" << what.column << "\" is ";
    if (known != nullptr)
      out << known->name;
    else
      out << "of the type with the number " << what.type << " (see pg_type)";
    if (what.member.empty())
      out << ", and the program takes it as ";
    else
      out << ", and the member \"" << what.member << "\" is ";
    out << what.wants;
    if (known != nullptr && !known->advice.empty())
      out << ": write " << known->advice << " behind it in the statement";
    else if (known == nullptr)
      out << ": write ::text behind it in the statement";
    break;
  }
  case number:
    out << "one value was asked for, and the statement gives more columns, or none";
    break;
  case no_rows:
    out << "the statement gives no rows: use execute(), or write `returning`";
    break;
  case null_value:
  case wrong_value:
    if (what.member.empty())
      out << "the value";
    else
      out << "the column for the member \"" << what.member << "\"";
    out << (what.why == null_value ? " has no value (NULL): make it a std::optional"
                                   : " is a time without an end or a beginning (infinity)");
    break;
  case broken_message:
    out << "the server's message is broken";
    break;
  }
  return out.text();
}

checked_row check_row(std::span<const std::byte> body, std::span<const wanted_column> wanted,
                      std::span<const column_place> places) noexcept {
  constexpr checked_row broken{row_check::broken_message};
  values_reader values(body);
  if (values.left() != places.size())
    return broken;
  checked_row found{row_check::good};
  for (const column_place& place : places) {
    const auto bytes = values.next();
    const auto& takes = wanted[place.member];
    if (bytes.data() == nullptr) {
      if (!takes.may_be_null && found.what == row_check::good)
        found = {row_check::null_value, takes.name};
    } else if (bytes.size() < place.skipped ||
               (place.skipped != 0 && bytes[0] != std::byte{1})) { // the one form of jsonb
      return broken;
    } else if (!takes.fits(bytes.subspan(place.skipped)) && found.what == row_check::good) {
      found = {row_check::wrong_value, takes.name};
    }
  }
  return values.ended() ? found : broken;
}

} // namespace vtr::postgres::detail
