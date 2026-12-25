// What names an address and a type for the printer (printer.hpp) where the build wrote the
// names into the program: on Linux and in an image.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <typeinfo>
#include <vtr/throw_trace/printer.hpp>

namespace vtr::throw_trace::detail {
namespace {

// More calls than this are not inlined into each other in one place; a table that says so is
// damaged, and would fill the log.
constexpr int max_inlined = 32;

// The types without a class of the program's that it may throw. The first ones' names are the
// C++ runtime's, not in the program's table; the last one's there is its whole template.
struct plain_type {
  std::string_view mangled;
  std::string_view name;
};
constexpr plain_type plain_types[] = {
    {"i", "int"},
    {"j", "unsigned int"},
    {"l", "long"},
    {"m", "unsigned long"},
    {"b", "bool"},
    {"c", "char"},
    {"d", "double"},
    {"PKc", "const char*"},
    {"NSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEEE", "std::string"},
};

// Reads a name of the Itanium C++ ABI (section 5.1) for the types that a library's exceptions
// have: `St12out_of_range`, `N6bakery6closedE`. The C++ runtime's own demangler takes memory
// from the heap. Any other name, one with template arguments for example, stays as it is.
class type_reader {
public:
  type_reader(std::string_view mangled, std::span<char> out) noexcept : rest_(mangled), out_(out) {}

  [[nodiscard]] std::string_view read() noexcept {
    const bool nested = take("N");
    const bool standard = take("St");
    if (standard)
      put("std");
    bool more = false;
    do {
      const std::size_t size = length();
      if (size == 0 || size > rest_.size())
        return {};
      if (size_ != 0)
        put("::");
      const std::string_view name = rest_.substr(0, size);
      put(name.starts_with("_GLOBAL__N_") ? "(anonymous namespace)" : name);
      rest_.remove_prefix(size);
      more = nested && !take("E");
    } while (more);
    return rest_.empty() && !full_ ? std::string_view(out_.data(), size_) : std::string_view();
  }

private:
  bool take(std::string_view prefix) noexcept {
    if (!rest_.starts_with(prefix))
      return false;
    rest_.remove_prefix(prefix.size());
    return true;
  }
  std::size_t length() noexcept {
    std::size_t value = 0;
    while (!rest_.empty() && rest_.front() >= '0' && rest_.front() <= '9' && value < 1000) {
      value = value * 10 + static_cast<std::size_t>(rest_.front() - '0');
      rest_.remove_prefix(1);
    }
    return value;
  }
  void put(std::string_view text) noexcept {
    full_ = full_ || text.size() > out_.size() - size_;
    if (full_)
      return;
    std::copy(text.begin(), text.end(), out_.begin() + static_cast<std::ptrdiff_t>(size_));
    size_ += text.size();
  }

  std::string_view rest_;
  std::span<char> out_;
  std::size_t size_ = 0; // written to out_
  bool full_ = false;    // out_ had no room for the name
};

} // namespace

void places_at(std::uintptr_t address, bool returns, place_sink each) noexcept {
  char function[256];
  char file[256];
  const program own = this_program();
  if (address <= own.start || address - 1 >= own.end) {
    const loaded_file in = file_at(address);
    each.place(each.to, {.module = in.name, .offset = address - in.start});
    return;
  }
  const auto offset = static_cast<std::uint32_t>(address - own.start);
  std::optional<line_table::position> at;
  if (returns && own.lines)
    at = own.lines->call_returning_to(offset);
  for (int i = 0; at && i < max_inlined; ++i) {
    const auto call = own.lines->inlined(at->inlined);
    if (!call)
      break;
    each.place(each.to, {.function = own.lines->function(call->function, function),
                         .file = own.lines->file(at->file, file),
                         .line = at->line});
    at = call->at;
  }
  place outer;
  std::uint32_t into = 0;
  if (own.names) // a return address can be the first byte of the next function
    outer.function = own.names->function_at(returns ? offset - 1 : offset, function, into);
  if (at && at->inlined == 0) { // else the place is one of a function that was left out
    outer.file = own.lines->file(at->file, file);
    outer.line = at->line;
  }
  each.place(each.to, outer);
}

std::string_view name_of(const std::type_info& type, std::span<char> out) noexcept {
  const std::string_view mangled = type.name();
  for (const plain_type& plain : plain_types)
    if (mangled == plain.mangled)
      return plain.name;
  const program own = this_program();
  const auto at = reinterpret_cast<std::uintptr_t>(mangled.data());
  if (own.names && at > own.start && at < own.end) {
    const auto offset = static_cast<std::uint32_t>(at - own.start);
    std::string_view name = own.names->type_at(offset, out);
    // GCC writes a `*` before the name of a type that only one file has, which name() skips.
    if (name.empty())
      name = own.names->type_at(offset - 1, out);
    if (!name.empty())
      return name;
  }
  const std::string_view name = type_reader(mangled, out).read();
  return name.empty() ? mangled : name;
}

} // namespace vtr::throw_trace::detail
