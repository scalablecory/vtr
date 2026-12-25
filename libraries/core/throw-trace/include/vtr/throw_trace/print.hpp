// Prints a caught exception, the calls that led to its throw and the tasks that waited for
// the one that threw (decision 0257). The same calls on Linux, on Windows and in an image:
//
//   std::invalid_argument: stod
//     #0 0x7ffff7ca9277 (libstdc++.so.6+0xa9277)
//     #1 __gnu_cxx::__stoa(...) at string_conversions.h:85
//     #2 std::stod(...) at basic_string.h:4200
//     #3 add_up(...) at bakery.cpp:10
//     #4 main at bakery.cpp:18
//     task bill()                       <- tasks that wait, if one of them threw
//   caused by bakery::closed: no flour  <- for std::throw_with_nested
//
// The program links vtr::throw-trace-capture, which records each throw (trace.hpp); without it
// a call of `print` does not link. CMake's `vtr_throw_trace(TARGET)` links it and writes the
// names, files and lines into the program. On Windows they come from the program's .pdb file.
// What has no name is printed as an address, and once `image: build ID at 0xSTART`, from which
// tools/symbolize/symbolize.py gives the names afterwards.
//
// A text or a name is printed with its control characters as `\x1b`, so what a stranger sent
// cannot look like a line of the trace or command a terminal. `what()` is cut at 1024 bytes.
//
// Printing takes no memory from a heap and no exception slot on Linux and in an image, so it
// works for std::bad_alloc. (On Windows, Microsoft's DbgHelp allocates; where it fails, a
// frame is printed as its file and the place in it.) Not for a signal or interrupt handler.
#pragma once

#include <concepts>
#include <exception>
#include <functional>
#include <string_view>
#include <type_traits>
#include <vtr/throw_trace/trace.hpp>

namespace vtr::throw_trace {

namespace detail {

// Where the lines go: `line(to, text)` takes one, and answers false to have no more.
struct line_sink {
  bool (*line)(void* to, std::string_view text) noexcept;
  void* to;
};
void print_to(const std::exception& thrown, line_sink sink) noexcept;
void print_to(const std::exception_ptr& thrown, line_sink sink) noexcept;

template <class Line>
line_sink sink_of(Line& line) noexcept {
  return {[](void* to, std::string_view text) noexcept {
            Line& call = *static_cast<Line*>(to);
            if constexpr (std::is_nothrow_invocable_v<Line&, std::string_view>) {
              std::invoke(call, text);
            } else {
              try {
                std::invoke(call, text);
              } catch (...) {
                return false; // a log that fails must not replace the failure it reports
              }
            }
            return true;
          },
          const_cast<void*>(static_cast<const void*>(__builtin_addressof(line)))};
}

} // namespace detail

// To standard error, or in an image to the board's console: each line is one write. From any
// thread (in an image, on the core that threw); the lines of two threads can alternate. In an
// image it returns when the console has taken the text, and nothing else on the core runs
// meanwhile.
void print(const std::exception& thrown) noexcept;
// Any exception, also one that is no std::exception: `print(std::current_exception())` in a
// `catch (...)`. A null pointer prints "no C++ exception".
void print(const std::exception_ptr& thrown) noexcept;

// The same, each line handed to `line`, a callable that takes a std::string_view: the text
// without its newline, valid during the call. What `line` throws ends the printing and goes no
// further. No lock is held during the call.
template <class Line>
  requires std::invocable<Line&, std::string_view>
void print(const std::exception& thrown, Line&& line) noexcept {
  detail::print_to(thrown, detail::sink_of(line));
}
template <class Line>
  requires std::invocable<Line&, std::string_view>
void print(const std::exception_ptr& thrown, Line&& line) noexcept {
  detail::print_to(thrown, detail::sink_of(line));
}

// From this call on, an exception that ends the program is printed first, under the line
// "terminate, with this exception:": one that nobody catches, one that leaves a noexcept
// function, and one that leaves a detached vtr::task (vtr/coro/detached.hpp). The program then
// ends as it would have, a terminate handler set before this call included. A handler set
// later replaces this one; a second call puts it back. (On Windows each thread has a terminate
// handler of its own: this covers the calling thread and those that start later. In an image
// it holds from the start of the program, wherever the call stands, and so it does on Linux
// for a detached task.)
void print_uncaught() noexcept;

} // namespace vtr::throw_trace
