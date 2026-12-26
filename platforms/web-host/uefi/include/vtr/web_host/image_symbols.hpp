// Symbols for a UEFI image: a web::symbol_source that names a return address and an
// exception's type from the image's embedded name table (`TRACE_NAMES`, decision 0107 item
// 10; vtr/throw_trace/names.hpp), classes each frame as the application's or the
// platform's by the same table, and describes the image by its build id and load address
// so tools/symbolize/symbolize.py can give the full names and lines from its ELF.
//
// Referring to the table is what puts it in the image: these functions name the linker
// script's `__trace_names` (tools/image-builder/uefi.ld), which is defined only for an
// image that refers to it, and elf2efi.py then appends the table there. Only an image
// whose application passes web::error_page instantiates them; any other image has no
// table and none of this code (hello_minimal's footprint gate).
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vtr/throw_trace/lines.hpp>
#include <vtr/throw_trace/names.hpp>
#include <vtr/web/errors.hpp>

// The linker script's (tools/image-builder/uefi.ld): the image's first byte, and the name
// table past its end. The platform runtime's (platforms/uefi-common/src/runtime.cpp): the
// image line, which the panic prints too.
// NOLINTBEGIN(readability-identifier-naming,bugprone-reserved-identifier): the linker's names
extern "C" const char __image_start[];
extern "C" const std::byte __trace_names[];
// NOLINTEND(readability-identifier-naming,bugprone-reserved-identifier)
extern "C" std::size_t vtr_image_line(char* out, std::size_t size) noexcept;

namespace vtr::web_host {

// The UEFI host's symbol_source (web::error_page's Symbols there).
struct image_symbols {
  // The function holding the return address `pc` (its name from the table, into `out`),
  // and pc's offset in it; empty when the table has none there.
  static std::string_view function_at(std::uintptr_t pc, std::span<char> out,
                                      std::uintptr_t& out_offset) noexcept {
    const auto table = throw_trace::name_table::open_at(__trace_names);
    const auto base = reinterpret_cast<std::uintptr_t>(__image_start);
    if (!table || pc <= base || pc - base > 0xffffffffU)
      return {};
    // pc - 1: a return address may be the first byte of the next function.
    std::uint32_t into = 0;
    const std::string_view name =
        table->function_at(static_cast<std::uint32_t>(pc - base - 1), out, into);
    if (!name.empty())
      out_offset = std::uintptr_t{into} + 1;
    return name;
  }
  // Whose code the function holding the return address `pc` is, by the table's classes
  // (trace_names.py, from the application's sources): unclassed when the image has no
  // table or an unclassed one, the platform's for a pc no function holds.
  static web::frame_origin origin_at(std::uintptr_t pc) noexcept {
    const auto table = throw_trace::name_table::open_at(__trace_names);
    if (!table || !table->classed())
      return web::frame_origin::unclassed;
    const auto base = reinterpret_cast<std::uintptr_t>(__image_start);
    if (pc <= base || pc - base > 0xffffffffU)
      return web::frame_origin::platform;
    return table->application_at(static_cast<std::uint32_t>(pc - base - 1))
               ? web::frame_origin::application
               : web::frame_origin::platform;
  }
  // From the line table behind the names, which has the calls of the application's functions:
  // the name of the application's function inlined at the call that returns to `pc`, the
  // innermost at `level` 0; empty past the last.
  static std::string_view inlined_at(std::uintptr_t pc, std::uint32_t level,
                                     std::span<char> out) noexcept {
    const auto lines = lines_for(pc);
    return lines ? lines->inlined_at(offset_of(pc), level, out) : std::string_view();
  }
  // The file and line of the call in the function at `level` ("hello.cpp:104"), into `out`, the
  // one that holds the call being behind the inlined ones; empty for a call the table lacks.
  static std::string_view place_at(std::uintptr_t pc, std::uint32_t level,
                                   std::span<char> out) noexcept {
    const auto lines = lines_for(pc);
    return lines ? lines->place_at(offset_of(pc), level, out) : std::string_view();
  }
  // The text of that line, in the image. trace_names.py writes the lines into the table when
  // the image has this function, which it knows by its name: change both.
  static std::string_view source_at(std::uintptr_t pc, std::uint32_t level) noexcept {
    const auto lines = lines_for(pc);
    return lines ? lines->source_at(offset_of(pc), level) : std::string_view();
  }
  // The readable name of the type whose name string is `mangled` (std::type_info::name,
  // which points into the image), or `mangled` as is when the table has none.
  static std::string_view type_name(const char* mangled, std::span<char> out) noexcept {
    const auto table = throw_trace::name_table::open_at(__trace_names);
    const auto at = reinterpret_cast<std::uintptr_t>(mangled);
    const auto base = reinterpret_cast<std::uintptr_t>(__image_start);
    if (table && at >= base && at - base <= 0xffffffffU) {
      const std::string_view name = table->type_at(static_cast<std::uint32_t>(at - base), out);
      if (!name.empty())
        return name;
    }
    return mangled;
  }
  // "build <id in hex> at <the image's start in hex>", into `out` (cut to its size): what
  // tools/symbolize/symbolize.py reads to check the ELF and place the addresses.
  static std::string_view image(std::span<char> out) noexcept {
    return {out.data(), vtr_image_line(out.data(), out.size())};
  }

private:
  // The line table behind the names; none for a pc outside the image.
  static std::optional<throw_trace::line_table> lines_for(std::uintptr_t pc) noexcept {
    const auto names = throw_trace::name_table::open_at(__trace_names);
    const auto base = reinterpret_cast<std::uintptr_t>(__image_start);
    if (!names || !names->lines_follow() || pc <= base || pc - base > 0xffffffffU)
      return std::nullopt;
    return throw_trace::line_table::open_at(__trace_names + names->size_bytes());
  }
  static std::uint32_t offset_of(std::uintptr_t pc) noexcept {
    return static_cast<std::uint32_t>(pc - reinterpret_cast<std::uintptr_t>(__image_start));
  }
};

} // namespace vtr::web_host
