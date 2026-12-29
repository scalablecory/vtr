// What a made-up server (made_up_database.hpp) is asked and what it answers: the values of a
// statement, and its reply. Hosted only.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include <vtr/time/time.hpp>

namespace vtr::postgres::testing {

// A number in the binary form of an integer of that many bytes.
inline std::string whole_number(std::int64_t value, int bytes = 8) {
  std::string out;
  for (int at = bytes - 1; at >= 0; --at)
    out.push_back(static_cast<char>(static_cast<std::uint64_t>(value) >> (8 * at)));
  return out;
}

// A column of a statement's rows.
struct column_type {
  std::string name;
  std::uint32_t type; // vtr/postgres/value.hpp has the numbers
};

// The values that came with a statement.
struct given_values {
  // One of them, as it came.
  struct one {
    std::optional<std::string> bytes; // nothing: NULL
    bool binary;
  };
  std::vector<one> all;
  std::uint32_t connection = 0; // the number of the one on which they came

  // The integer at a place, from its binary form or its text.
  [[nodiscard]] std::int64_t whole(std::size_t at) const {
    const std::string& bytes = all.at(at).bytes.value(); // NOLINT(value-call)
    if (!all[at].binary)
      return std::stoll(bytes);
    std::uint64_t value = (bytes.empty() || (bytes[0] & 0x80) == 0) ? 0 : ~std::uint64_t{0};
    for (const char byte : bytes)
      value = value << 8 | static_cast<unsigned char>(byte);
    return static_cast<std::int64_t>(value);
  }
  [[nodiscard]] const std::string& text(std::size_t at) const {
    return all.at(at).bytes.value(); // NOLINT(value-call)
  }
};

// What the server answers to one statement.
struct reply {
  using row = std::vector<std::optional<std::string>>;
  std::vector<row> rows = {};
  std::string tag = {}; // empty: "SELECT" with the number of rows
  // An error, when `code` is not empty: a SQLSTATE and what is said with it.
  std::string code = {};
  std::string message = {};
  std::string constraint = {};
  // How long the server works on it. Meanwhile it takes nothing else on that connection.
  time::duration takes = {};
  // The connection ends then: with the error above as the last word, or without a word.
  bool ends = false;
  // What the statement does, for a test that keeps the data: called behind `takes`, before the
  // answer or the end, and not for a statement that was given up. `status` is the transaction's,
  // as status() has it.
  std::function<void(char status)> does = {};

  static reply of(std::vector<row> rows) { return {.rows = std::move(rows)}; }
  static reply done(std::string tag) { return {.tag = std::move(tag)}; }
  static reply refuse(std::string code, std::string message, std::string constraint = {}) {
    return {.code = std::move(code),
            .message = std::move(message),
            .constraint = std::move(constraint)};
  }
};

} // namespace vtr::postgres::testing
