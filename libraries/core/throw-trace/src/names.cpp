// The embedded name table's reader (names.hpp). The layout is
// tools/image-builder/trace_names.py's: change both.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vtr/throw_trace/names.hpp>

namespace vtr::throw_trace {
namespace {

constexpr std::size_t header_bytes = 24;
constexpr std::uint16_t version = 2;
// The header's flag for a classed table, and a function row's name bit for an application's
// function.
constexpr unsigned classed_flag = 1;
constexpr std::uint32_t application_bit = 0x80000000U;
constexpr std::size_t function_row = 12;
constexpr std::size_t type_row = 8;
// A name's longest length (one length byte).
constexpr std::size_t max_name = 255;

std::uint32_t load32(std::span<const std::byte> bytes, std::size_t at) noexcept {
  return static_cast<std::uint32_t>(bytes[at]) | static_cast<std::uint32_t>(bytes[at + 1]) << 8 |
         static_cast<std::uint32_t>(bytes[at + 2]) << 16 |
         static_cast<std::uint32_t>(bytes[at + 3]) << 24;
}

} // namespace

std::optional<name_table> name_table::open(std::span<const std::byte> bytes) noexcept {
  if (bytes.size() < header_bytes || bytes[0] != std::byte{'V'} || bytes[1] != std::byte{'T'} ||
      bytes[2] != std::byte{'R'} || bytes[3] != std::byte{'N'})
    return std::nullopt;
  const auto load16 = [&](std::size_t at) {
    return static_cast<std::uint16_t>(static_cast<unsigned>(bytes[at]) |
                                      static_cast<unsigned>(bytes[at + 1]) << 8);
  };
  name_table t;
  t.block_ = static_cast<std::uint8_t>(bytes[6]);
  t.classed_ = (static_cast<unsigned>(bytes[7]) & classed_flag) != 0;
  const std::uint32_t total = load32(bytes, 8);
  t.functions_ = load32(bytes, 12);
  t.types_ = load32(bytes, 16);
  t.names_ = load32(bytes, 20);
  if (load16(4) != version || t.block_ == 0 || total > bytes.size() || total < header_bytes)
    return std::nullopt;
  const std::uint64_t blocks = (std::uint64_t{t.names_} + t.block_ - 1) / t.block_;
  const std::uint64_t names_at = header_bytes + std::uint64_t{t.functions_} * function_row +
                                 std::uint64_t{t.types_} * type_row + blocks * 4;
  if (names_at > total)
    return std::nullopt;
  t.bytes_ = bytes.first(total);
  t.restarts_at_ = static_cast<std::size_t>(names_at - blocks * 4);
  t.names_at_ = static_cast<std::size_t>(names_at);
  return t;
}

std::optional<name_table> name_table::open_at(const std::byte* at) noexcept {
  const std::span<const std::byte> header(at, header_bytes);
  if (header[0] != std::byte{'V'} || header[1] != std::byte{'T'} || header[2] != std::byte{'R'} ||
      header[3] != std::byte{'N'})
    return std::nullopt;
  return open({at, std::max<std::size_t>(load32(header, 8), header_bytes)});
}

std::optional<std::uint64_t>
name_table::appended_at(std::span<const std::byte, footer_bytes> footer,
                        std::uint64_t file_size) noexcept {
  if (footer[4] != std::byte{'V'} || footer[5] != std::byte{'T'} || footer[6] != std::byte{'R'} ||
      footer[7] != std::byte{'N'})
    return std::nullopt;
  const std::uint64_t size = load32(footer, 0);
  if (size < header_bytes || file_size < footer_bytes || size > file_size - footer_bytes)
    return std::nullopt;
  return file_size - footer_bytes - size;
}

std::uint32_t name_table::word(std::size_t at) const noexcept { return load32(bytes_, at); }

std::string_view name_table::name(std::uint32_t index, std::span<char> out) const noexcept {
  if (index >= names_ || out.empty())
    return {};
  // Decode from the block's restart point up to `index`: each name shares a prefix with
  // the one before, so the name is rebuilt in `text`.
  char text[max_name];
  std::size_t length = 0;
  const std::size_t end = bytes_.size();
  const std::uint32_t restart = word(restarts_at_ + std::size_t{index / block_} * 4);
  if (restart >= end - names_at_)
    return {};
  std::size_t at = names_at_ + restart;
  for (std::uint32_t i = index - index % block_; i <= index; ++i) {
    std::size_t shared = 0;
    if (i % block_ != 0) {
      if (at >= end)
        return {};
      shared = std::min(static_cast<std::size_t>(bytes_[at++]), length);
    }
    if (at >= end)
      return {};
    const std::size_t suffix =
        std::min({static_cast<std::size_t>(bytes_[at++]), end - at, max_name - shared});
    for (std::size_t k = 0; k < suffix; ++k)
      text[shared + k] = static_cast<char>(bytes_[at + k]);
    at += suffix;
    length = shared + suffix;
  }
  const std::size_t size = std::min(length, out.size());
  std::copy_n(text, size, out.data());
  return {out.data(), size};
}

std::size_t name_table::row_at(std::uint32_t offset) const noexcept {
  // The last function starting at or before `offset`.
  std::uint32_t low = 0;
  std::uint32_t high = functions_;
  while (low < high) {
    const std::uint32_t mid = low + (high - low) / 2;
    if (word(header_bytes + std::size_t{mid} * function_row) <= offset)
      low = mid + 1;
    else
      high = mid;
  }
  if (low == 0)
    return 0;
  const std::size_t row = header_bytes + std::size_t{low - 1} * function_row;
  if (offset - word(row) >= word(row + 4))
    return 0;
  return row;
}

std::string_view name_table::function_at(std::uint32_t offset, std::span<char> out,
                                         std::uint32_t& out_into) const noexcept {
  const std::size_t row = row_at(offset);
  if (row == 0)
    return {};
  out_into = offset - word(row);
  return name(word(row + 8) & ~application_bit, out);
}

bool name_table::application_at(std::uint32_t offset) const noexcept {
  const std::size_t row = row_at(offset);
  return classed_ && row != 0 && (word(row + 8) & application_bit) != 0;
}

std::string_view name_table::type_at(std::uint32_t offset, std::span<char> out) const noexcept {
  const std::size_t rows = header_bytes + std::size_t{functions_} * function_row;
  std::uint32_t low = 0;
  std::uint32_t high = types_;
  while (low < high) {
    const std::uint32_t mid = low + (high - low) / 2;
    const std::uint32_t at = word(rows + std::size_t{mid} * type_row);
    if (at == offset)
      return name(word(rows + std::size_t{mid} * type_row + 4), out);
    if (at < offset)
      low = mid + 1;
    else
      high = mid;
  }
  return {};
}

} // namespace vtr::throw_trace
