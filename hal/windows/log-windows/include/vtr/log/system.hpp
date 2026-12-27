// A program's log in one line:
//
//   log::console_logger lg;
//   lg.info<log::cat::app, "ready on port {port}">(8080);
//
// It is `log::logger` with its clock, its output and its sink. log-linux has a header of
// the same path with the same class, so a program for both systems is the same text; in
// CMake `log-system` is the one of the two for the system that is built for. (mirrored in
// `hal/linux/log-linux/include/vtr/log/system.hpp`: change both)
#pragma once

#include <concepts>
#include <cstdint>
#include <utility>
#include <vtr/log/logger.hpp>
#include <vtr/log/windows.hpp>
#include <vtr/time/system_clock.hpp>

namespace vtr::log {

// Where a console_logger writes.
enum class stream : std::uint8_t { standard_error, standard_output };

// A logger that writes to a console, a pipe or a file from a thread of its own, so that the
// program never waits for it: a line that finds no room is dropped, counted, and told of in
// the log. Coloured on a console, unless NO_COLOR is set and not empty. Times count from the
// logger's start. One at a time in a process, as console_out.
//
// Calls put lines in a ring of `Config::ring_records`; flush(), drain_some() or a task of
// log::drain hands them to that thread, and the end of the logger what is left. Like any
// log::logger it belongs to one thread (or to Config's cores).
template <std::derived_from<config> Config = config>
class console_logger : public logger<Config, sinks<console_sink<windows_console::console_out>>> {
public:
  using output_type = windows_console::console_out;
  using console_type = console_sink<output_type>;

  // Throws: as console_out's constructor.
  explicit console_logger(stream to = stream::standard_error)
      : console_logger(output_type({.handle = to == stream::standard_output
                                                  ? windows_console::standard_output()
                                                  : nullptr})) {}
  // To an output of its own: `console_out({.handle = file})` for one.
  explicit console_logger(output_type out) noexcept
      : logger<Config, sinks<console_type>>(clock_, console_on(std::move(out))) {}
  ~console_logger() { flush(); }

  // Hands over every line that has been logged.
  void flush() noexcept {
    while (this->drain_some(Config::ring_records) != 0) {
    }
  }
  // For its times (`set_utc_offset`), and its output's counts (`out().dropped_lines()`).
  [[nodiscard]] console_type& console() noexcept { return this->sinks().template get<0>(); }

private:
  static constexpr time::system_clock clock_{};
  static sinks<console_type> console_on(output_type out) noexcept {
    const console_options options = out.console_options(clock_.now());
    return sinks<console_type>(console_type(std::move(out), options));
  }
};

} // namespace vtr::log
