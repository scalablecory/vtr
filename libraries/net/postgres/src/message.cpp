#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string_view>
#include <vtr/postgres/message.hpp>

namespace vtr::postgres {

bool leaves_texts_alone(std::span<const std::byte> body) noexcept {
  body_reader reader(body);
  const std::string_view name = reader.text();
  const std::string_view value = reader.text();
  if (!reader.ended())
    return false;
  if (name == "client_encoding")
    return value == "UTF8";
  return name != "standard_conforming_strings" || value == "on";
}

std::optional<server_words> read_words(std::span<const std::byte> body) noexcept {
  server_words words;
  body_reader reader(body);
  while (true) {
    const char field = static_cast<char>(reader.byte());
    if (field == 0)
      break;
    const std::string_view text = reader.text();
    switch (field) {
    case 'V': // as S, and in English whatever the server speaks
      words.severity = text;
      break;
    case 'S':
      if (words.severity.empty())
        words.severity = text;
      break;
    case 'C':
      words.code = text;
      break;
    case 'M':
      words.message = text;
      break;
    case 'D':
      words.detail = text;
      break;
    case 'H':
      words.hint = text;
      break;
    case 'P':
      words.position = text;
      break;
    case 't':
      words.table = text;
      break;
    case 'c':
      words.column = text;
      break;
    case 'n':
      words.constraint = text;
      break;
    default: // one that this protocol gained later, or that nobody here asks for
      break;
    }
  }
  if (!reader.ended() || words.code.empty())
    return std::nullopt;
  return words;
}

std::optional<column> columns_reader::next() noexcept {
  if (left_ == 0)
    return std::nullopt;
  --left_;
  column found{};
  found.name = reader_.text();
  reader_.take(4 + 2); // the table and the column's place there
  found.type = reader_.four();
  reader_.take(2 + 4); // the type's size and modifier
  found.format = reader_.two();
  if (!reader_.whole()) {
    left_ = 0;
    return std::nullopt;
  }
  return found;
}

std::uint64_t rows_of(std::string_view tag) noexcept {
  // "INSERT 0 5", "SELECT 5": the number behind the last space.
  const std::size_t space = tag.rfind(' ');
  if (space == tag.npos || space + 1 == tag.size())
    return 0;
  std::uint64_t rows = 0;
  for (const char digit : tag.substr(space + 1)) {
    if (digit < '0' || digit > '9' || rows > (std::numeric_limits<std::uint64_t>::max() - 9) / 10)
      return 0;
    rows = rows * 10 + static_cast<unsigned>(digit - '0');
  }
  return rows;
}

} // namespace vtr::postgres
