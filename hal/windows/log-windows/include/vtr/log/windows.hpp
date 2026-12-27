// The log console's Windows side (decision 0214): an output for `log::console_sink` that
// never makes its caller wait, `vtr/log/linux.hpp`'s fd_out::never_blocking's counterpart.
//
//   using console = log::console_sink<log::windows_console::console_out>;
//   log::windows_console::console_out out;
//   const auto options = out.console_options(clock.now());
//   console c(std::move(out), options);
//
// A Windows console has no writes that do not block, and one stops for as long as a user
// selects text in its window. So a thread of this object's does the writing: write() copies
// the line into a ring of bytes and returns. A line that does not fit is dropped whole and
// counted, and the next one that fits follows a notice of how many were lost ("log: 12 lines
// dropped: the output was not ready").
//
// One producer: every line comes from the thread that wrote the first (asserted).
//
// A panic waits for the ring before it prints, so the last lines are seen first, and does not
// print to a console that is stuck, where it would never end (panic_hook,
// vtr/core/panic.hpp). A crash of another kind loses the lines still in the ring, and so does
// an end that skips the destructor: std::exit, or Ctrl+C where the program has no handler.
//
// A program that wants a log and no parts takes `console_logger` (vtr/log/system.hpp).
#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>
#include <vtr/log/console.hpp>
#include <vtr/time/time.hpp>

namespace vtr::log::windows_console {

// Writes up to `size` bytes to `handle` and returns how many it took; 0 for a failure. Runs
// on the writer thread. The end of an output, and a panic, cancel the I/O call that it is in:
// it then returns and begins no other, for which the end would wait however long it takes.
using write_function = std::size_t (*)(void* handle, const char* bytes, std::size_t size) noexcept;

// This process's standard output, for output_options::handle. When it has none, a handle that
// takes nothing: each line is then dropped and counted, and none goes to standard error.
[[nodiscard]] void* standard_output() noexcept;

// How a console_out writes.
struct output_options {
  // What to write to: the caller's, which outlives the process or the output. Null is the
  // process's standard error.
  void* handle = nullptr;
  // The ring's size, and so the longest line. At least 1 KiB.
  std::size_t ring_bytes = 64 * 1024;
  // How long the destructor waits for the ring to empty.
  time::duration end_wait = time::seconds(1);
  // Another way to write, in place of WriteConsoleW for a console and WriteFile for the rest.
  write_function write = nullptr;
};

// See the top of this file. One at a time per process: a panic knows only one, and the end of
// one takes the console's escape sequences from another. To replace one, end it first.
class console_out {
public:
  // Throws: state_conflict (exists) while another lives; invalid_argument for a ring under
  // 1 KiB; out_of_space or io_failure when Windows refuses the thread or its event;
  // std::bad_alloc for the ring.
  explicit console_out(const output_options& options = {});
  console_out(console_out&& other) noexcept : state_(std::exchange(other.state_, nullptr)) {}
  console_out& operator=(console_out&& other) noexcept {
    if (this != &other) {
      close();
      state_ = std::exchange(other.state_, nullptr);
    }
    return *this;
  }
  // Writes what the ring holds, for at most end_wait. A write that is stuck then is canceled;
  // if Windows cannot end it, the thread is left with its memory.
  ~console_out() { close(); }

  // A piece of a line; the one that ends with a newline ends the line. Never waits.
  void write(std::string_view piece) noexcept;
  // Lines dropped because the ring was full, or because the write failed.
  [[nodiscard]] std::uint64_t dropped_lines() const noexcept;
  // Writes that failed. Each lost what it was given, at most 1 KiB.
  [[nodiscard]] std::uint64_t failures() const noexcept;
  // Always false: the caller never waits for the output's reader.
  [[nodiscard]] static bool blocks() noexcept { return false; }
  // Options for the sink: colours on a console that takes them, unless NO_COLOR is set and
  // not empty (no-color.org); uptime from `uptime_origin`, on the logger's clock.
  [[nodiscard]] log::console_options console_options(time::instant uptime_origin) const noexcept;

  struct state; // of the implementation

private:
  void close() noexcept;
  state* state_; // shared with the writer thread; the last of the two frees it
};

} // namespace vtr::log::windows_console
