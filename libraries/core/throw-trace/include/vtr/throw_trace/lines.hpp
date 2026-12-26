// A program's table of source lines (decision 0257 item 7): for each call in it, the file, the
// line and the functions that the compiler inlined there.
//
// tools/image-builder/trace_names.py writes it, right after the name table (names.hpp), from
// the program's debug information; its comment gives the layout (change both). The process
// therefore never reads debug information itself. Every offset and count is checked against
// the table's size, and an inlined call's outer call always has a smaller number, so a damaged
// table gives a wrong line or none, and neither a read outside it nor a loop.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace vtr::throw_trace {

// A view of a table in memory, whose bytes outlive it.
class line_table {
public:
  // A line of a source file, both by number; `inlined`, when not 0, is the number of the
  // inlined call that the line lies in.
  struct position {
    std::uint32_t inlined = 0;
    std::uint32_t file = 0;
    std::uint32_t line = 0;
  };
  // An inlined call: where it stands, which function was inlined there, and whether that is one
  // of the application's (never in a table written without the application's sources).
  struct inlined_call {
    position at;
    std::uint32_t function = 0;
    bool application = false;
  };

  // The table at the start of `bytes`, which may run on past it; std::nullopt when the bytes
  // do not start with a table of this version, or its parts do not fit its size or `bytes`.
  [[nodiscard]] static std::optional<line_table> open(std::span<const std::byte> bytes) noexcept;
  // The table at `at`, whose size its header gives: for an image's table, which the linker
  // places and whose first `header_bytes` are readable.
  [[nodiscard]] static std::optional<line_table> open_at(const std::byte* at) noexcept;
  static constexpr std::size_t header_bytes = 36;

  // Where the call stands that returns to `offset` (from the program's start); std::nullopt
  // when the table has no such call.
  [[nodiscard]] std::optional<position> call_returning_to(std::uint32_t offset) const noexcept;
  // The inlined call `number`, whose own `at.inlined` is smaller; std::nullopt for 0 and for
  // a number the table does not have.
  [[nodiscard]] std::optional<inlined_call> inlined(std::uint32_t number) const noexcept;
  // The name of an inlined function, and of a file (without its directory), into `out` (cut
  // to its size); empty when there is none.
  [[nodiscard]] std::string_view function(std::uint32_t number, std::span<char> out) const noexcept;
  [[nodiscard]] std::string_view file(std::uint32_t number, std::span<char> out) const noexcept;

  // The call that returns to `offset` for a reader of the application's sources: `level` counts
  // the application's functions inlined there, the innermost 0, and after them the function
  // that holds the call. What else is inlined there is passed over.
  //
  // The name of the inlined function at `level`, into `out` (cut to its size); empty at the
  // function that holds the call and past it.
  [[nodiscard]] std::string_view inlined_at(std::uint32_t offset, std::uint32_t level,
                                            std::span<char> out) const noexcept;
  // Where that function makes the call, or the one inlined in it: "hello.cpp:104", into `out`.
  // Empty when the table has no such call or level, or `out` is too short for all of it.
  [[nodiscard]] std::string_view place_at(std::uint32_t offset, std::uint32_t level,
                                          std::span<char> out) const noexcept;
  // The text of that line, in the table: without its indentation, "..." where the statement
  // goes on in another line. Empty when the table does not hold it. Hidden, so that a program
  // that exports its symbols keeps it only when it calls it.
  [[nodiscard, gnu::visibility("hidden")]] std::string_view
  source_at(std::uint32_t offset, std::uint32_t level) const noexcept;

  [[nodiscard]] std::size_t size_bytes() const noexcept { return bytes_.size(); }
  [[nodiscard]] std::uint32_t calls() const noexcept { return calls_; }

private:
  // A part of the table: a word for each block of rows, where the block starts in the part,
  // then the rows.
  struct part {
    std::uint32_t at = 0, size = 0;
  };
  // Reads on through a part, and says when it was asked for more than there is.
  struct reader {
    std::span<const std::byte> bytes;
    bool past = false;
    std::uint32_t number() noexcept;
    std::int32_t difference() noexcept;
  };
  enum part_name : std::uint8_t {
    call_rows,
    inlined_rows,
    function_rows,
    file_rows,
    source_rows,
    parts
  };

  line_table() = default;
  [[nodiscard]] reader block(part_name from, std::uint32_t index) const noexcept;
  [[nodiscard]] std::string_view text(part_name from, std::uint32_t number,
                                      std::span<char> out) const noexcept;
  // The place in the function at `level`: it lies in inlined call `inlined`, or in none when it
  // is the one that holds the call.
  [[nodiscard]] std::optional<position> at_level(std::uint32_t offset,
                                                 std::uint32_t level) const noexcept;

  std::span<const std::byte> bytes_; // the whole table
  std::uint32_t calls_ = 0;          // its rows of calls
  std::uint32_t inlined_ = 0;        // its inlined calls, numbered from 1
  std::array<part, parts> parts_{};
};

} // namespace vtr::throw_trace
