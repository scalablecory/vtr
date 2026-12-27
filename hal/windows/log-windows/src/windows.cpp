// console_out: the ring, its writer thread and what a panic does with them. Contracts in
// vtr/log/windows.hpp, reasons in decision 0214.
#include <vtr/log/windows.hpp>

#include <algorithm>
#include <atomic>
#include <charconv>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <vtr/core/failure.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/sync/rings.hpp>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

namespace vtr::log::windows_console {

namespace {
// The most given to one write. A panic takes a console that finishes none in stuck_ms for
// stuck, so a console slower than 4 KiB/s counts as that.
constexpr std::size_t most_per_write = 1024;
constexpr ULONGLONG stuck_ms = 250;
// How long a panic waits for a console that does move.
constexpr ULONGLONG moving_ms = 2000;
// How long after that a panic may take to print before the writer thread ends the process.
constexpr DWORD panic_print_ms = 5000;

std::size_t write_file(void* handle, const char* bytes, std::size_t size) noexcept {
  DWORD written = 0;
  if (::WriteFile(handle, bytes, static_cast<DWORD>(size), &written, nullptr) == 0)
    return 0;
  return written;
}

// UTF-8 whatever the console's code page, which is the user's and stays as it is. A cancelled
// WriteConsoleW fails, so none follows it (see console_out::state::stop).
std::size_t write_console(void* handle, const char* bytes, std::size_t size) noexcept {
  wchar_t text[most_per_write]; // no more units than bytes
  const int units = ::MultiByteToWideChar(CP_UTF8, 0, bytes, static_cast<int>(size), text,
                                          static_cast<int>(most_per_write));
  for (int done = 0; done < units;) {
    DWORD written = 0;
    if (::WriteConsoleW(handle, text + done, static_cast<DWORD>(units - done), &written, nullptr) ==
            0 ||
        written == 0)
      return 0;
    done += static_cast<int>(written);
  }
  return size;
}

// How much of `text` goes into one write: up to its last newline, else to the end of its last
// whole UTF-8 sequence.
std::size_t whole_part(std::string_view text) noexcept {
  if (const std::size_t end = text.rfind('\n'); end != text.npos)
    return end + 1;
  std::size_t last = text.size() - 1;
  while (last > 0 && text.size() - last < 4 && (text[last] & 0xc0) == 0x80)
    --last;
  const auto lead = static_cast<unsigned char>(text[last]);
  const std::size_t length = lead >= 0xf0 ? 4 : lead >= 0xe0 ? 3 : lead >= 0xc0 ? 2 : 1;
  return last != 0 && last + length > text.size() ? last : text.size();
}

[[noreturn]] void refused() {
  if (const DWORD code = ::GetLastError();
      code == ERROR_NOT_ENOUGH_MEMORY || code == ERROR_NO_SYSTEM_RESOURCES)
    raise<out_of_space>(errc::no_buffer_space);
  raise<io_failure>(errc::io_failure);
}
} // namespace

struct console_out::state {
  explicit state(const output_options& options);
  state(const state&) = delete;
  state& operator=(const state&) = delete;
  ~state() {
    if (event != nullptr)
      ::CloseHandle(event);
  }

  // The producer's.
  void write(std::string_view piece) noexcept;
  bool append(std::string_view piece) noexcept;
  bool append_notice() noexcept;
  void commit() noexcept;

  // The writer thread's.
  static DWORD WINAPI run(void* self) noexcept;
  void restore_mode() noexcept;
  void write_lines() noexcept;
  void put(std::string_view text) noexcept;
  [[noreturn]] void watch_panic() noexcept;

  // The end's, for a writer whose time is over.
  void end_writer() noexcept;

  // A panicking thread's. vtr::panic_hook calls the first, which prints the message if
  // make_way() says that the console takes it.
  static bool on_panic(const char* message, const char* file, unsigned line) noexcept;
  bool make_way() noexcept;

  void release() noexcept {
    if (owners.fetch_sub(1, std::memory_order_acq_rel) == 1)
      delete this;
  }

  // Set before the thread starts, and constant.
  void* handle;
  write_function write_some;
  bool error_stream;         // the panic's own output
  bool colors = false;       // a console that takes escape sequences
  bool mode_changed = false; // it did not until the constructor asked; the writer undoes that
  DWORD mode = 0;            // a console's, as it was
  time::duration end_wait;
  std::size_t capacity;
  std::unique_ptr<char[]> ring;
  HANDLE event = nullptr;  // auto-reset; wakes the writer
  HANDLE thread = nullptr; // close() closes it
  DWORD thread_id = 0;

  std::atomic<int> owners{2}; // the output and the thread

  // Bytes since the start. The ring holds [written, published): whole lines.
  std::atomic<std::uint64_t> published{0}; // the producer's
  std::atomic<std::uint64_t> written{0};   // the writer's
  sync::wake_flag<> asleep;

  // The producer's alone.
  DWORD producer = 0;           // its thread, from the first line on
  std::uint64_t filled = 0;     // the current line's end, not published yet
  std::uint64_t unreported = 0; // lines dropped and in no notice yet
  bool in_line = false;
  bool dropping = false; // the current line does not fit

  std::atomic<std::uint64_t> dropped{0}; // lines: the producer's and the writer's
  std::atomic<std::uint64_t> failures{0};
  bool cut = false; // the writer's: a part of the line it is in was lost

  // CancelSynchronousIo cancels the I/O call that the thread is in, and returns when the
  // thread is in none. Another one that it begins at once is waited for and not cancelled, for
  // good if it is stuck. So give_up and yield are set before a cancel, and the writer begins
  // no I/O after it sees either.
  std::atomic<bool> stop{false};      // the writer ends when the ring is empty
  std::atomic<bool> give_up{false};   // it ends at once
  std::atomic<bool> panicking{false}; // it watches the panic when the ring is empty
  std::atomic<bool> yield{false};     // it does so at once
  std::atomic<bool> watching{false};  // it does
  // One call is left to a writer that was given up: the console's mode. It asks first, and
  // end_writer() allows it between two cancels.
  enum class last_call : std::uint8_t { none, asked, allowed };
  std::atomic<last_call> mode_call{last_call::none};
};

namespace {
// The output a panic waits for, and how many panics may be using it: the count goes up before
// the pointer is read, so close() can clear the pointer and then wait for them.
constinit std::atomic<console_out::state*> current{nullptr};
constinit std::atomic<int> panics{0};

// Whether an output lives: from before it changes the console's mode until its thread has put
// the mode back, or was given up.
constinit std::atomic<bool> taken{false};
struct claim {
  claim() {
    if (taken.exchange(true))
      raise<state_conflict>(errc::exists);
  }
  claim(const claim&) = delete;
  claim& operator=(const claim&) = delete;
  ~claim() {
    if (!kept)
      taken.store(false);
  }
  bool kept = false; // the output was made: its end gives the claim back
};
} // namespace

// --- the producer ---------------------------------------------------------------------------

bool console_out::state::append(std::string_view piece) noexcept {
  if (piece.size() > capacity - (filled - written.load(std::memory_order_acquire)))
    return false;
  const auto at = static_cast<std::size_t>(filled % capacity);
  const std::size_t first = std::min(piece.size(), capacity - at);
  std::memcpy(ring.get() + at, piece.data(), first);
  std::memcpy(ring.get(), piece.data() + first, piece.size() - first);
  filled += piece.size();
  return true;
}

bool console_out::state::append_notice() noexcept {
  if (unreported == 0)
    return true;
  char text[96] = "log: "; // 5, at most 20 digits, at most 41
  char* at = std::to_chars(text + 5, text + 25, unreported).ptr;
  const std::string_view tail = unreported == 1 ? " line dropped: the output was not ready\n"
                                                : " lines dropped: the output was not ready\n";
  std::memcpy(at, tail.data(), tail.size());
  return append(std::string_view(text, static_cast<std::size_t>(at - text) + tail.size()));
}

void console_out::state::commit() noexcept {
  unreported = 0; // the notice, if one was due, is in what is published here
  published.store(filled, std::memory_order_release);
  if (asleep.should_ring())
    ::SetEvent(event);
}

void console_out::state::write(std::string_view piece) noexcept {
  if (piece.empty())
    return;
  if (!in_line) {
    const DWORD here = ::GetCurrentThreadId();
    if (producer == 0)
      producer = here;
    VTR_ASSERT(producer == here); // one producer
    in_line = true;
    filled = published.load(std::memory_order_relaxed);
    dropping = !append_notice();
  }
  if (!dropping && !append(piece))
    dropping = true;
  if (piece.back() != '\n')
    return;
  in_line = false;
  if (!dropping)
    return commit();
  dropped.fetch_add(1, std::memory_order_relaxed);
  ++unreported;
}

// --- the writer thread ----------------------------------------------------------------------

DWORD WINAPI console_out::state::run(void* self) noexcept {
  auto& on = *static_cast<state*>(self);
  on.write_lines();
  // Here and not in close(): a console that is stuck may hold this call too.
  if (on.mode_changed)
    on.restore_mode();
  on.release();
  return 0;
}

void console_out::state::restore_mode() noexcept {
  // If give_up is not set here, the last write ended before any cancel began.
  if (give_up.load()) {
    auto none = last_call::none;
    mode_call.compare_exchange_strong(none, last_call::asked);
    while (mode_call.load() != last_call::allowed)
      ::WaitForSingleObject(event, INFINITE);
  }
  ::SetConsoleMode(handle, mode);
}

void console_out::state::write_lines() noexcept {
  char text[most_per_write];
  for (;;) {
    if (yield.load(std::memory_order_acquire))
      watch_panic();
    const std::uint64_t from = written.load(std::memory_order_relaxed);
    const std::uint64_t held = published.load(std::memory_order_acquire) - from;
    if (held == 0) {
      if (panicking.load(std::memory_order_acquire))
        watch_panic();
      if (stop.load(std::memory_order_acquire) && published.load(std::memory_order_acquire) == from)
        return;
      asleep.prepare_sleep();
      if (published.load(std::memory_order_acquire) == from &&
          !stop.load(std::memory_order_acquire) && !panicking.load(std::memory_order_acquire))
        ::WaitForSingleObject(event, INFINITE);
      asleep.awake();
      continue;
    }
    if (give_up.load(std::memory_order_acquire))
      return;
    const auto size = static_cast<std::size_t>(std::min<std::uint64_t>(held, most_per_write));
    const auto at = static_cast<std::size_t>(from % capacity);
    const std::size_t first = std::min(size, capacity - at);
    std::memcpy(text, ring.get() + at, first);
    std::memcpy(text + first, ring.get(), size - first);
    const std::size_t part = whole_part(std::string_view(text, size));
    put(std::string_view(text, part));
    written.store(from + part, std::memory_order_release);
  }
}

void console_out::state::put(std::string_view text) noexcept {
  std::string_view left = text;
  while (!left.empty()) {
    const std::size_t took = write_some(handle, left.data(), left.size());
    if (took == 0)
      break;
    left.remove_prefix(std::min(took, left.size()));
    if (give_up.load() || yield.load())
      break;
  }
  // What is left is lost: it is not tried again, which could go on for good.
  if (!left.empty())
    failures.fetch_add(1, std::memory_order_relaxed);
  // The line under way was cut before this write, or is cut in it.
  std::uint64_t lines = 0;
  for (std::size_t i = 0; i < text.size(); ++i) {
    cut |= i >= text.size() - left.size();
    if (text[i] == '\n')
      lines += std::exchange(cut, false);
  }
  if (lines != 0)
    dropped.fetch_add(lines, std::memory_order_relaxed);
}

void console_out::state::watch_panic() noexcept {
  watching.store(true, std::memory_order_release);
  ::Sleep(panic_print_ms);
  std::abort(); // the console stuck in the panic's own print
}

// --- a panic --------------------------------------------------------------------------------

bool console_out::state::make_way() noexcept {
  if (::GetCurrentThreadId() == thread_id)
    return false; // nobody would be left to end a print that is stuck
  const std::uint64_t last = published.load(std::memory_order_acquire);
  panicking.store(true, std::memory_order_release);
  ::SetEvent(event);
  const ULONGLONG start = ::GetTickCount64();
  ULONGLONG moved = start;
  ULONGLONG now = start;
  std::uint64_t at = written.load(std::memory_order_acquire);
  while (at < last && now - moved < stuck_ms && now - start < moving_ms) {
    ::Sleep(1);
    now = ::GetTickCount64();
    if (const std::uint64_t next = written.load(std::memory_order_acquire); next != at) {
      at = next;
      moved = now;
    }
  }
  const bool stuck = at < last && now - moved >= stuck_ms;
  if (stuck && error_stream)
    return false;
  // The writer has to be out of its write to watch the print.
  yield.store(true, std::memory_order_release);
  for (int i = 0; i < 50 && !watching.load(std::memory_order_acquire); ++i) {
    if (i >= 20)
      ::CancelSynchronousIo(thread);
    ::Sleep(5);
  }
  // Another output that is stuck says nothing about standard error.
  return watching.load(std::memory_order_acquire) || !error_stream;
}

bool console_out::state::on_panic(const char* message, const char* file, unsigned line) noexcept {
  panics.fetch_add(1); // for good: the process ends
  state* const output = current.load();
  if (output == nullptr)
    return true;
  // Written here, as vtr::panic would: the C runtime's first print takes memory from the
  // heap, and any print takes stderr's lock, and another thread may hold either for good.
  char text[most_per_write];
  std::size_t size = 0;
  const auto add = [&](std::string_view part) {
    part = part.substr(0, sizeof text - 2 - size);
    std::memcpy(text + size, part.data(), part.size());
    size += part.size();
  };
  char digits[16];
  for (const std::string_view part :
       {std::string_view("vtr panic: "), std::string_view(message), std::string_view(" ("),
        std::string_view(file), std::string_view(":"),
        std::string_view(digits, std::to_chars(digits, digits + sizeof digits, line).ptr),
        std::string_view(")")})
    add(part);
  text[size++] = '\n';
  text[size] = '\0';
  if (output->make_way()) {
    const HANDLE console = ::GetStdHandle(STD_ERROR_HANDLE);
    DWORD ignored = 0;
    (void)(::GetConsoleMode(console, &ignored) != 0 ? &write_console : &write_file)(console, text,
                                                                                    size);
  } else if (::IsDebuggerPresent() != 0) {
    // Without a debugger this call may wait for a program that listens to every process.
    ::OutputDebugStringA(text);
  }
  return false;
}

// --- the output ----------------------------------------------------------------------------

void* standard_output() noexcept {
  void* const output = ::GetStdHandle(STD_OUTPUT_HANDLE);
  return output != nullptr ? output : INVALID_HANDLE_VALUE;
}

console_out::state::state(const output_options& options)
    : handle(options.handle != nullptr ? options.handle : ::GetStdHandle(STD_ERROR_HANDLE)),
      write_some(options.write), error_stream(handle == ::GetStdHandle(STD_ERROR_HANDLE)),
      end_wait(options.end_wait), capacity(options.ring_bytes) {
  if (capacity < most_per_write)
    raise<invalid_argument>(errc::invalid_argument);
  ring = std::make_unique_for_overwrite<char[]>(capacity);
  event = ::CreateEventW(nullptr, FALSE, FALSE, nullptr);
  if (event == nullptr)
    refused();
  const bool console = ::GetConsoleMode(handle, &mode) != 0;
  if (write_some == nullptr)
    write_some = console ? &write_console : &write_file;
  if (console) {
    mode_changed = (mode & ENABLE_VIRTUAL_TERMINAL_PROCESSING) == 0 &&
                   ::SetConsoleMode(handle, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING) != 0;
    colors = mode_changed || (mode & ENABLE_VIRTUAL_TERMINAL_PROCESSING) != 0;
  }
}

console_out::console_out(const output_options& options) : state_(nullptr) {
  claim only;
  auto made = std::make_unique<state>(options);
  made->thread = ::CreateThread(nullptr, 256 * 1024, &state::run, made.get(),
                                STACK_SIZE_PARAM_IS_A_RESERVATION, &made->thread_id);
  if (made->thread == nullptr) {
    const DWORD code = ::GetLastError();
    if (made->mode_changed)
      ::SetConsoleMode(made->handle, made->mode);
    ::SetLastError(code);
    refused();
  }
  state_ = made.release();
  only.kept = true;
  current.store(state_);
  __atomic_store_n(&panic_hook, &state::on_panic, __ATOMIC_RELEASE);
}

void console_out::write(std::string_view piece) noexcept { state_->write(piece); }

std::uint64_t console_out::dropped_lines() const noexcept {
  return state_->dropped.load(std::memory_order_relaxed);
}

std::uint64_t console_out::failures() const noexcept {
  return state_->failures.load(std::memory_order_relaxed);
}

log::console_options console_out::console_options(time::instant uptime_origin) const noexcept {
  const char* const refusal = std::getenv("NO_COLOR");
  return {.colors = state_->colors && (refusal == nullptr || refusal[0] == '\0'),
          .uptime_origin = uptime_origin};
}

void console_out::state::end_writer() noexcept {
  give_up.store(true);
  const auto allow = [this] {
    mode_call.store(last_call::allowed);
    ::SetEvent(event);
  };
  // Again and again: the thread may have been between two calls.
  for (int i = 0; i < 20; ++i) {
    if (mode_call.load() == last_call::asked)
      allow();
    else
      ::CancelSynchronousIo(thread);
    if (::WaitForSingleObject(thread, 10) == WAIT_OBJECT_0)
      return;
  }
  allow(); // nobody cancels any more
}

void console_out::close() noexcept {
  state* const on = std::exchange(state_, nullptr);
  if (on == nullptr)
    return;
  current.store(nullptr);
  if (panics.load() != 0)
    return; // the process is ending, and the panic needs the thread
  if (on->unreported != 0 && !on->in_line) {
    on->filled = on->published.load(std::memory_order_relaxed);
    if (on->append_notice())
      on->commit();
  }
  on->stop.store(true, std::memory_order_release);
  ::SetEvent(on->event);
  const auto wait_ms = std::clamp<std::int64_t>(on->end_wait.ns / 1'000'000, 0, INFINITE - 1);
  if (::WaitForSingleObject(on->thread, static_cast<DWORD>(wait_ms)) != WAIT_OBJECT_0)
    on->end_writer();
  ::CloseHandle(on->thread);
  on->release();
  taken.store(false);
}

} // namespace vtr::log::windows_console
