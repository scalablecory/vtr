// What somebody types at a computer, for a program behind serial.hpp's port (decision 0280): a
// line, or a key. For those who write the part of a board; the program calls the part's functions.
//
//   usb_device::typing keys;                           // outlives the tasks that read
//   const auto line = co_await keys.read_line();       // a typed_line, up to 80 characters
//   const char key = co_await keys.read();
//   ... after device.poll():  keys.serve(text, cable), and keys.resume()
//
// **A line is shown while it is typed**, since a terminal shows nothing by itself, and Backspace
// takes the last character back. CR, LF, and CR LF end it. An empty line is one too. Other control
// characters, NUL and the arrow keys are nothing. Bytes from 0x80 on are taken as they are: whether
// they are good UTF-8 is not looked at, and Backspace takes a whole character. A longer line than
// `typed_line` holds is dropped to its end, and the terminal is told at once; the read goes on.
// read() shows nothing. It gives each byte but NUL, an arrow key as its three, and Enter as '\n'.
//
// **Nothing is lost without a word.** What the program has not read yet waits in the computer, for
// `patience` after the last read ended: a program computes, and asks again. After that, and before
// the first read, what comes is thrown away, for a computer waits up to 30 s with the end of a
// terminal whose text nobody took (Linux). The next read tells the terminal. A read that is stopped
// or destroyed keeps what was typed of its line for the next read_line(). A port that is closed or
// opened ends a line that has no end.
//
// **A port that sends back what it gets** (Linux, before a terminal has switched its echo off)
// would give the program its own words as commands, and what is shown here would go in circles. So
// each opening begins with serial.hpp's question. Until its echo has come, or nothing has for
// `answered_within`, all that comes is kept back, neither shown nor given. After an echo it
// is thrown away, and so is all else until the port is opened again; the terminal is told. Without
// one it counts. An echo that comes later than that is still known, until a line that began after
// that time has ended: from then on somebody types, and the two characters mean nothing.
// What this cannot see: an echo that is later than a whole line that was typed meanwhile.
#pragma once

#include <array>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vtr/core/panic.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/time/time.hpp>
#include <vtr/usb_device/controller.hpp>
#include <vtr/usb_device/serial.hpp>

namespace vtr::usb_device {

// A line as it was typed, without its end. It is a value: it stays what it is when the next is
// read. Compare it (`line == "on"`), or give it a name and use it as a std::string_view.
class typed_line {
public:
  static constexpr std::size_t most = 80; // characters; bytes, for those beyond ASCII

  [[nodiscard]] std::string_view view() const& noexcept { return {text_.data(), size_}; }
  operator std::string_view() const& noexcept { return view(); }
  // A view of a line that has no name would be of nothing.
  std::string_view view() const&& = delete;
  operator std::string_view() const&& = delete;
  // With a NUL at its end, for print's %s.
  [[nodiscard]] const char* c_str() const& noexcept { return text_.data(); }
  const char* c_str() const&& = delete;
  [[nodiscard]] std::size_t size() const noexcept { return size_; }
  [[nodiscard]] bool empty() const noexcept { return size_ == 0; }

  friend bool operator==(const typed_line& a, std::string_view b) noexcept { return a.view() == b; }
  friend bool operator==(const typed_line& a, const typed_line& b) noexcept {
    return a.view() == b.view();
  }

  // For `typing` only. add() is false when it is full.
  bool add(char next) noexcept {
    if (size_ == most)
      return false;
    text_[size_++] = next;
    return true;
  }
  // The last character, of UTF-8 all its bytes. False: there was none.
  bool take_back() noexcept {
    if (size_ == 0)
      return false;
    bool more = true;
    while (more && size_ != 0) {
      more = (static_cast<unsigned char>(text_[--size_]) & 0xc0) == 0x80;
      text_[size_] = '\0';
    }
    return true;
  }

private:
  std::array<char, most + 1> text_{};
  std::uint8_t size_ = 0;
};

// The reader of what is typed (above). One task reads at a time.
class typing : detail::listener {
  struct waiter;

public:
  // How long a program may be busy between two reads before what is typed is thrown away.
  static constexpr time::duration patience = time::seconds(5);
  // The longest time between two characters that wait here, however much the program says.
  static constexpr time::duration slowest = time::milliseconds(20);
  // An answer that has not begun so long after the computer took the question is none, for now.
  static constexpr time::duration answered_within = time::milliseconds(100);
  // The same for a computer that does not take the question: it takes no text either.
  static constexpr time::duration asked_within = time::seconds(1);

  // The await of one read. `What` is typed_line or char; with a token it gives an optional, empty
  // when it was stopped.
  template <class What, bool Stops>
  class reading;

  constexpr typing() noexcept : listener{.told = &hear} {}
  typing(const typing&) = delete;
  typing& operator=(const typing&) = delete;
  // The tasks end first.
  ~typing() { VTR_ASSERT(waiter_ == nullptr); }

  // The next line, and the next key. Panics when another task waits in either.
  [[nodiscard]] reading<typed_line, false> read_line() noexcept;
  [[nodiscard]] reading<typed_line, true> read_line(io::cancel_token stop) noexcept;
  [[nodiscard]] reading<char, false> read() noexcept;
  [[nodiscard]] reading<char, true> read(io::cancel_token stop) noexcept;

  // For the part of the board, after each device::poll(): takes what came to `text`, a serial, and
  // shows it there. True when the device wants to be polled again for it.
  bool serve(auto& text, auto& cable) noexcept;
  // Resumes the task whose read has ended, if there is one. From the program's loop only.
  bool resume() noexcept;
  // As it was made, for another `text`. No task waits.
  void begin_anew() noexcept;
  // The program has ended, and a task that waits is not resumed. serve() goes on: it throws away
  // what still comes, or the computer would wait with it.
  void no_more() noexcept;

private:
  struct waiter {
    std::coroutine_handle<> task{};
    typed_line* line = nullptr; // where the line goes, or null for a key
    char key = '\0';
    bool done = false;
    bool canceled = false; // set by the token's callback
  };
  // Within an escape sequence, as an arrow key sends it.
  enum class escape : std::uint8_t { none, begun, bracket, one_more };
  // A port was opened or closed at this place: what came until then is another program's.
  // `doubtful`: that may have been the board's own text, sent back.
  struct border {
    bool here = false, doubtful = false;
  };
  // The question of this opening. While it is open, an echo may still come; while it is also not
  // quiet, all that comes may be one. `after_text`: other text may have gone out before it.
  struct asking {
    bool open = false, quiet = false, after_text = false;
    bool counted = false; // it is quiet, and before_ was set then
  };
  // Linux sends a control character back as '^' and a letter.
  static constexpr std::string_view question_shown = "^A^B";

  static void hear(detail::listener& who, sign what, time::instant now) noexcept;
  void mark_border() noexcept;
  void begin_or_end(auto& text) noexcept;
  bool take(auto& text, auto& cable) noexcept;
  void look_for_echo(auto& text, std::size_t from) noexcept;
  bool step(auto& text) noexcept;
  void pass_border(auto& text) noexcept;
  bool throw_away(auto& text) noexcept;
  void give(auto& text, char c, bool fresh) noexcept;
  void edit(auto& text, char c, bool fresh) noexcept;
  bool in_escape(char c) noexcept;
  void end(bool fresh) noexcept;
  void drop_line(auto& text) noexcept;
  void tell(auto& text, std::string_view what) noexcept;
  [[nodiscard]] std::size_t left() const noexcept { return size_ - at_; }

  waiter* waiter_ = nullptr;
  time::instant listens_until_{}; // the past: nobody wants what comes
  time::instant asked_at_{};      // when it was to be asked, was taken, or something came since
  time::instant given_at_{};      // the last character that was used
  // The border behind what is here, and the one behind the packet that waits.
  border border_{}, next_border_{};
  asking asked_{};
  bool heard_ = false;     // `text` tells of what happens
  bool open_ = false;      // somebody has the port open, as far as it was told
  bool deaf_ = false;      // this opening's port sends back what it gets
  bool told_deaf_ = false; // and one since the computer met the device did
  // What came and is not used: from at_ to size_. Room for a packet beside as much again.
  std::array<char, 2 * packet_bytes> came_{};
  std::uint8_t at_ = 0, size_ = 0;
  std::uint8_t echoed_ = 0; // the last characters of it that may begin the question's echo
  std::uint8_t before_ = 0; // the first ones, that came before the question was quiet
  bool wanted_ = false;     // listens_until_ is that of a read
  bool gone_ = false;       // something was thrown away, and nobody was told
  bool skipping_ = false;   // to the end of the line
  bool after_cr_ = false;   // an LF now belongs to the CR before it
  escape escape_ = escape::none;
  typed_line line_{}; // as far as it was typed
};

// The await of one read (above). It takes its place when it is awaited, and leaves it when it ends.
template <class What, bool Stops>
class [[nodiscard]] typing::reading : waiter {
public:
  reading(typing& from, io::cancel_token stop) noexcept : from_(&from), stop_(stop) {
    if constexpr (std::is_same_v<What, typed_line>)
      this->line = &value_;
  }
  reading(const reading&) = delete;
  reading& operator=(const reading&) = delete;
  ~reading() {
    if (from_->waiter_ == this)
      from_->waiter_ = nullptr;
  }

  bool await_ready() noexcept {
    if (from_->waiter_ != nullptr)
      vtr::panic("usb text: two tasks read what is typed: let one read, and tell the other");
    this->canceled = stop_.requested();
    return this->canceled;
  }
  void await_suspend(std::coroutine_handle<> who) noexcept {
    this->task = who;
    from_->waiter_ = this;
    if constexpr (Stops) {
      told_.whom = this;
      (void)stop_.register_callback(told_, [](io::cancel_registration* self) noexcept {
        static_cast<told*>(self)->whom->canceled = true;
      });
    }
  }
  std::conditional_t<Stops, std::optional<What>, What> await_resume() noexcept {
    if constexpr (Stops)
      if (!this->done)
        return std::nullopt;
    if constexpr (std::is_same_v<What, typed_line>)
      return value_;
    else
      return this->key;
  }

private:
  struct told : io::cancel_registration {
    waiter* whom = nullptr;
  };
  struct never {};

  typing* from_;
  io::cancel_token stop_;
  [[no_unique_address]] std::conditional_t<Stops, told, never> told_{};
  [[no_unique_address]] std::conditional_t<std::is_same_v<What, typed_line>, What, never> value_{};
};

inline auto typing::read_line() noexcept -> reading<typed_line, false> { return {*this, {}}; }
inline auto typing::read_line(io::cancel_token stop) noexcept -> reading<typed_line, true> {
  return {*this, stop};
}
inline auto typing::read() noexcept -> reading<char, false> { return {*this, {}}; }
inline auto typing::read(io::cancel_token stop) noexcept -> reading<char, true> {
  return {*this, stop};
}

} // namespace vtr::usb_device

#include <vtr/usb_device/detail/typing_impl.hpp> // IWYU pragma: export
