#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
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

row_check check_row(std::span<const std::byte> body, std::span<const wanted_column> wanted,
                    std::span<const column_place> places) noexcept {
  values_reader values(body);
  if (values.left() != places.size())
    return row_check::broken_message;
  row_check found = row_check::good;
  for (const column_place& place : places) {
    const auto bytes = values.next();
    const auto& takes = wanted[place.member];
    if (bytes.data() == nullptr) {
      if (!takes.may_be_null)
        found = row_check::null_value;
    } else if (bytes.size() < place.skipped ||
               (place.skipped != 0 && bytes[0] != std::byte{1})) { // the one form of jsonb
      return row_check::broken_message;
    } else if (!takes.fits(bytes.subspan(place.skipped)) && found == row_check::good) {
      found = row_check::wrong_value;
    }
  }
  return values.ended() ? found : row_check::broken_message;
}

} // namespace vtr::postgres::detail
