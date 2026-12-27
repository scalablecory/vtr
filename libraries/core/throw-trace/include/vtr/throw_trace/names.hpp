// An image's embedded function-name table (decision 0107 item 10, `TRACE_NAMES`): how a
// program with no symbol table of its own names the return addresses of a trace and the
// types of its exceptions.
//
// The table is written at link time by tools/image-builder/trace_names.py, whose comment
// gives the layout (change both), into an image that refers to it (web_host's
// image_symbols does, through the linker script's `__trace_names`); an image that does
// not carries none. It holds each function's start and size and each type-name string's
// address, all as offsets from the image's start, and a short readable name for each:
// demangled at build time, template arguments shown as `<...>`, parameters as `()` or
// `(...)`. A table built with the application's sources also classes each function as
// the application's or the platform's (`application_at`). The full name and the line are
// the offline symbolizer's
// (tools/symbolize/symbolize.py, from the image's ELF).
//
// A hosted program (a Linux executable, a twin's test binary) carries the table appended
// to its file instead, after the last byte the ELF names, followed by a footer
// (`appended_at`; trace_names.py --append writes both): the program reads it back from
// its own file (throw-trace-linux's vtr/throw_trace/appended.hpp).
//
// The reader checks every offset and length against the table's own size, so a table
// that is not one (no magic, a wrong version, a count past its end) is refused by `open`
// and a damaged name is cut, never read past.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vtr/throw_trace/detail/numbers.hpp>

namespace vtr::throw_trace {

// A view of a table in memory (the image's, or a test's bytes). It holds no copy: the
// bytes outlive it.
class name_table {
public:
  // The table at the start of `bytes`, which may run on past it; std::nullopt when the
  // bytes do not start with a table of this version, or its counts do not fit its size or
  // `bytes`.
  [[nodiscard]] static std::optional<name_table> open(std::span<const std::byte> bytes) noexcept;
  // The table at `at`, whose size its own header gives: for an image's table, which is
  // where the image says (`__trace_names`) and whose first `header_bytes` are readable.
  [[nodiscard]] static std::optional<name_table> open_at(const std::byte* at) noexcept;
  static constexpr std::size_t header_bytes = 28;

  // The size of the footer after a table appended to a file: the table's size (u32,
  // little-endian), then the magic `VTRN`.
  static constexpr std::size_t footer_bytes = 8;
  // Where in a file of `file_size` bytes, whose last bytes are `footer`, the appended
  // table starts; std::nullopt when they are no footer (no magic) or its size is shorter
  // than a table's header or does not fit before it. `open` checks the table itself.
  [[nodiscard]] static std::optional<std::uint64_t>
  appended_at(std::span<const std::byte, footer_bytes> footer, std::uint64_t file_size) noexcept;

  // The name of the function holding `offset` (from the image's start), written into `out`
  // (cut to its size), and `offset - start` in `out_into`; empty when no function holds
  // it. For a return address, look up `pc - 1` (a call may be a function's last
  // instruction) and add the 1 back to the offset.
  [[nodiscard]] std::string_view function_at(std::uint32_t offset, std::span<char> out,
                                             std::uint32_t& out_into) const noexcept;
  // Whether the table classes its functions as the application's or the platform's
  // (trace_names.py, from the application's sources), and whether the function holding
  // `offset` is the application's: false when the table is unclassed or no function holds
  // it.
  [[nodiscard]] bool classed() const noexcept { return classed_; }
  [[nodiscard]] bool application_at(std::uint32_t offset) const noexcept;
  // The name of the type whose name string (std::type_info::name) is at `offset`, into
  // `out`; empty when the table has no type there.
  [[nodiscard]] std::string_view type_at(std::uint32_t offset, std::span<char> out) const noexcept;

  // Whether a line table (lines.hpp) starts right behind this one.
  [[nodiscard]] bool lines_follow() const noexcept {
    return (static_cast<unsigned>(bytes_[7]) & 2U) != 0; // the header's second flag
  }

  // The table's size in bytes, and its counts.
  [[nodiscard]] std::size_t size_bytes() const noexcept { return bytes_.size(); }
  [[nodiscard]] std::uint32_t functions() const noexcept { return functions_; }
  [[nodiscard]] std::uint32_t types() const noexcept { return types_; }

private:
  // A function's row: its start and size (offsets from the image's start), and its name's
  // number times two, plus one when it is the application's.
  struct row {
    std::uint32_t start = 0, size = 0, name = 0;
  };

  name_table() = default;
  [[nodiscard]] std::uint32_t word(std::size_t at) const noexcept;
  [[nodiscard]] detail::number_reader rows(std::uint32_t index) const noexcept;
  // The row of the function holding `offset`; std::nullopt when none does, or the rows
  // are damaged.
  [[nodiscard]] std::optional<row> row_at(std::uint32_t offset) const noexcept;
  [[nodiscard]] std::string_view name(std::uint32_t index, std::span<char> out) const noexcept;

  std::span<const std::byte> bytes_; // the whole table
  std::uint32_t functions_ = 0;      // rows of (start, size, name), in blocks
  std::uint32_t rows_bytes_ = 0;     // the size of the function rows' part
  std::uint32_t types_ = 0;          // rows of (at, name)
  std::uint32_t names_ = 0;          // distinct names
  std::uint16_t block_ = 0;          // names per restart point
  bool classed_ = false;             // the header's classed flag
  std::size_t restarts_at_ = 0;      // where the restart offsets start
  std::size_t names_at_ = 0;         // where the name bytes start
};

} // namespace vtr::throw_trace
