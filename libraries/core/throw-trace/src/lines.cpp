// The line table's reader (lines.hpp). The layout is tools/image-builder/trace_names.py's:
// change both.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vtr/throw_trace/lines.hpp>

namespace vtr::throw_trace {
namespace {

constexpr std::uint32_t magic = 0x334c5456;   // "VTL3", the layout's version in it
constexpr std::uint32_t rows_per_block = 32;  // of calls and of inlined calls
constexpr std::uint32_t texts_per_block = 16; // of functions and of files

std::uint32_t word(std::span<const std::byte> bytes, std::size_t at) noexcept {
  return static_cast<std::uint32_t>(bytes[at]) | static_cast<std::uint32_t>(bytes[at + 1]) << 8 |
         static_cast<std::uint32_t>(bytes[at + 2]) << 16 |
         static_cast<std::uint32_t>(bytes[at + 3]) << 24;
}

} // namespace

std::optional<line_table> line_table::open(std::span<const std::byte> bytes) noexcept {
  if (bytes.size() < header_bytes || word(bytes, 0) != magic)
    return std::nullopt;
  const std::uint32_t total = word(bytes, 4);
  line_table t;
  t.calls_ = word(bytes, 8);
  t.inlined_ = word(bytes, 12);
  std::uint64_t at = header_bytes;
  for (std::size_t i = 0; i < parts; ++i) {
    t.parts_[i] = {.at = static_cast<std::uint32_t>(at), .size = word(bytes, 16 + 4 * i)};
    at += t.parts_[i].size;
  }
  if (total > bytes.size() || at != total)
    return std::nullopt;
  t.bytes_ = bytes.first(total);
  return t;
}

std::optional<line_table> line_table::open_at(const std::byte* at) noexcept {
  const std::span<const std::byte> header(at, header_bytes);
  if (word(header, 0) != magic)
    return std::nullopt;
  return open({at, std::max<std::size_t>(word(header, 4), header_bytes)});
}

// A number of at most five bytes, seven bits each, the lowest first. Never inlined, as `block`
// and `inlined`, and the callers are cold (built for size): a failure's page or log has time,
// and an image pays for every copy.
[[gnu::noinline]] std::uint32_t line_table::reader::number() noexcept {
  std::uint32_t value = 0;
  for (unsigned shift = 0; shift < 35; shift += 7) {
    if (bytes.empty()) {
      past = true;
      return 0;
    }
    const auto c = static_cast<std::uint32_t>(bytes.front());
    bytes = bytes.subspan(1);
    value |= (c & 127U) << shift;
    if (c < 128)
      break;
  }
  return value;
}

// A difference: 0, -1, 1, -2 as 0, 1, 2, 3.
std::int32_t line_table::reader::difference() noexcept {
  const std::uint32_t folded = number();
  return static_cast<std::int32_t>((folded >> 1) ^ (0U - (folded & 1U)));
}

// The rows of block `index` of a part, to the part's end; past the end when it has none.
[[gnu::noinline]] line_table::reader line_table::block(part_name from,
                                                       std::uint32_t index) const noexcept {
  const auto rows = bytes_.subspan(parts_[from].at, parts_[from].size);
  if (index >= rows.size() / 4)
    return {.bytes = {}, .past = true};
  const std::uint32_t start = word(rows, std::size_t{index} * 4);
  if (start >= rows.size())
    return {.bytes = {}, .past = true};
  return {.bytes = rows.subspan(start), .past = false};
}

[[gnu::cold]] std::optional<line_table::position>
line_table::call_returning_to(std::uint32_t offset) const noexcept {
  // The last block that starts at or before `offset`.
  std::uint32_t low = 0;
  std::uint32_t high = calls_ / rows_per_block + (calls_ % rows_per_block != 0 ? 1U : 0U);
  while (low < high) {
    const std::uint32_t mid = low + (high - low) / 2;
    reader first = block(call_rows, mid);
    if (first.past)
      return std::nullopt;
    if (first.number() <= offset)
      low = mid + 1;
    else
      high = mid;
  }
  if (low == 0)
    return std::nullopt;
  // A block's first row is written out; each other as its difference from the one before.
  reader rows = block(call_rows, low - 1);
  std::uint32_t at = rows.number();
  position p{.inlined = rows.number(), .file = rows.number(), .line = rows.number()};
  const std::uint32_t count = std::min(rows_per_block, calls_ - (low - 1) * rows_per_block);
  for (std::uint32_t i = 1; i < count && at < offset && !rows.past; ++i) {
    const std::uint32_t step = rows.number();
    at += step >> 1;
    if ((step & 1U) != 0) {
      p.inlined += static_cast<std::uint32_t>(rows.difference());
      p.file = rows.number();
    }
    p.line += static_cast<std::uint32_t>(rows.difference());
  }
  if (rows.past || at != offset)
    return std::nullopt;
  return p;
}

[[gnu::noinline]] std::optional<line_table::inlined_call>
line_table::inlined(std::uint32_t number) const noexcept {
  if (number == 0 || number > inlined_)
    return std::nullopt;
  reader rows = block(inlined_rows, (number - 1) / rows_per_block);
  inlined_call call;
  for (std::uint32_t i = 0; i <= (number - 1) % rows_per_block; ++i) {
    call.at = {.inlined = rows.number(), .file = rows.number(), .line = rows.number()};
    const std::uint32_t function = rows.number();
    call.function = function >> 1;
    call.application = (function & 1U) != 0;
  }
  if (rows.past || call.at.inlined >= number)
    return std::nullopt;
  return call;
}

[[gnu::cold]] std::string_view line_table::text(part_name from, std::uint32_t number,
                                                std::span<char> out) const noexcept {
  reader rows = block(from, number / texts_per_block);
  std::size_t length = 0;
  for (std::uint32_t i = 0; i <= number % texts_per_block; ++i) {
    // The first bytes are those of the text before; a cut text stays cut.
    length = std::min<std::size_t>(rows.number(), length);
    const std::uint32_t more = rows.number();
    if (rows.past || more > rows.bytes.size())
      return {};
    for (std::uint32_t k = 0; k < more && length < out.size(); ++k)
      out[length++] = static_cast<char>(rows.bytes[k]);
    rows.bytes = rows.bytes.subspan(more);
  }
  return {out.data(), length};
}

std::string_view line_table::function(std::uint32_t number, std::span<char> out) const noexcept {
  return text(function_rows, number, out);
}
std::string_view line_table::file(std::uint32_t number, std::span<char> out) const noexcept {
  return text(file_rows, number, out);
}

[[gnu::cold]] line_table::named_place line_table::place_at(std::uint32_t offset,
                                                           std::span<char> out) const noexcept {
  std::optional<position> at = call_returning_to(offset);
  std::optional<inlined_call> in; // the application's function that `at` lies in, once found
  // Each inlined call stands in one with a smaller number (inlined checks it), so this ends.
  while (at && at->inlined != 0) {
    in = inlined(at->inlined);
    if (in && in->application)
      break;
    at = in ? std::optional(in->at) : std::nullopt;
  }
  if (!at)
    return {};
  const std::size_t name = file(at->file, out).size();
  char digits[10]; // the line, its last digit first
  std::size_t count = 0;
  for (std::uint32_t rest = at->line; count == 0 || rest != 0; rest /= 10)
    digits[count++] = static_cast<char>('0' + rest % 10);
  if (name == 0 || out.size() - name <= count)
    return {};
  out[name] = ':';
  std::reverse_copy(digits, digits + count, out.begin() + static_cast<std::ptrdiff_t>(name + 1));
  const std::size_t size = name + 1 + count;
  return {.inlined =
              at->inlined != 0 ? function(in->function, out.subspan(size)) : std::string_view(),
          .at = {out.data(), size},
          .source = source(at->file, at->line)};
}

// The text of a line, or empty: the part's rows one after the other, since it has only those
// of the application's calls.
[[gnu::noinline]] std::string_view line_table::source(std::uint32_t file,
                                                      std::uint32_t line) const noexcept {
  reader rows = block(source_rows, 0);
  while (!rows.past && !rows.bytes.empty()) {
    const std::uint32_t in = rows.number(), number = rows.number(), size = rows.number();
    if (rows.past || size > rows.bytes.size())
      break;
    if (in == file && number == line)
      return {reinterpret_cast<const char*>(rows.bytes.data()), size};
    rows.bytes = rows.bytes.subspan(size);
  }
  return {};
}

} // namespace vtr::throw_trace
