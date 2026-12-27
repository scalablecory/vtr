// Between the printing of a trace (src/print.cpp) and what differs by system: how an exception
// is taken apart (src/causes.cpp, src/causes_microsoft.cpp), and what names an address and
// takes a line (src/image.cpp, hal/linux/throw-trace-linux, hal/windows/throw-trace-windows).
// Not for applications.
#pragma once

#include <cstddef>
#include <cstdint>
#include <exception>
#include <optional>
#include <span>
#include <string_view>
#include <typeinfo>
#include <vtr/throw_trace/lines.hpp>
#include <vtr/throw_trace/names.hpp>
#include <vtr/throw_trace/trace.hpp>

namespace vtr::throw_trace::detail {

// An exception as a printer needs it. It holds nothing: the exception outlives it.
struct view {
  const void* object = nullptr;                  // the thrown object; null: no C++ exception
  const std::type_info* type = nullptr;          // its type
  const std::exception* exception = nullptr;     // the std::exception in it, or null
  const std::nested_exception* nested = nullptr; // what keeps its cause, or null
};
// The exception that `held` holds, found without a throw.
[[nodiscard]] view view_of(const std::exception_ptr& held) noexcept;
[[nodiscard]] view view_of(const std::exception& thrown) noexcept;
// Prints it where print(thrown) prints.
void print_to(const view& thrown) noexcept;
// Prints, where print(thrown) prints, `count` awaited frames as an exception's trace lists its
// tasks (`more`: the chain went on), under `heading` (decision 0107 item 4: a panic's and
// std::terminate's coroutines, src/current.cpp).
void print_tasks(std::string_view heading, const std::uintptr_t* frames, std::size_t count,
                 bool more) noexcept;
// The same for the frame running on this core and those that wait for it; nothing when none
// runs. With VTR_ASYNC_FRAMES only (src/current.cpp).
void print_current_tasks(std::string_view heading) noexcept;
// Windows: the exception that this thread has thrown and no handler has got yet, for a
// terminate handler that runs while the stack is unwound; no object when there is none. And
// the view of an object from what its throw raised (its _ThrowInfo and that one's image).
[[nodiscard]] view on_its_way() noexcept;
[[nodiscard]] view view_of_throw(const void* object, const void* info, const void* image) noexcept;
// The exception_ptr's thrown object, or null: the address `find` matches.
[[nodiscard]] const void* object_of(const std::exception_ptr& held) noexcept;

// The record of the live exception at `object`, as `find` (the capture's).
[[nodiscard]] std::optional<record> find_at(const void* object) noexcept;
// Throws that found no memory for a record since the program began, on any thread.
[[nodiscard]] std::uint32_t dropped_in_all() noexcept;

// Where a call is. Empty texts: not known. The texts are valid during the call that hands
// them out.
struct place {
  std::string_view function = {};
  std::string_view file = {};
  std::uint32_t line = 0;
  std::string_view module = {}; // of an address outside the program: its file,
  std::uintptr_t offset = 0;    // and the address's place in it
};
// Hands `each` what is known of the code at `address`: first the functions inlined there,
// the innermost first, last the function itself; always at least one place. `returns`: the
// address is a return address, whose call lies before it; otherwise a function's start.
struct place_sink {
  void (*place)(void* to, const detail::place& at) noexcept;
  void* to;
};
void places_at(std::uintptr_t address, bool returns, place_sink each) noexcept;

// The readable name of `type`, into `out`, or its name as it is where none is known.
[[nodiscard]] std::string_view name_of(const std::type_info& type, std::span<char> out) noexcept;

// "build ID at 0xSTART" of the running program, into `out`: symbolize.py's `image:` line.
[[nodiscard]] std::string_view program_line(std::span<char> out) noexcept;

// Writes `text`, whose last byte is a newline, in one write.
void write_line(std::string_view text) noexcept;

// Windows: `run` is called on each thread that starts from now on, before its own code.
void on_each_new_thread(void (*run)() noexcept) noexcept;

// The tables written into the program, and the addresses it takes: what src/places.cpp reads
// on Linux and in an image.
struct program {
  std::optional<name_table> names;
  std::optional<line_table> lines;
  std::uintptr_t start = 0, end = 0;
};
[[nodiscard]] program this_program() noexcept;
// The loaded file that holds `address`, and where it is loaded; an empty name when none does.
struct loaded_file {
  std::string_view name;
  std::uintptr_t start = 0;
};
[[nodiscard]] loaded_file file_at(std::uintptr_t address) noexcept;

} // namespace vtr::throw_trace::detail
