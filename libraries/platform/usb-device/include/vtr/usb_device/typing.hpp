// What somebody types at a computer, for a program behind serial.hpp's port (decision 0280): a
// line, or a key. For those who write the part of a board; the program calls the part's functions.
//
//   usb_device::typing keys;                           // outlives the tasks that read
//   const auto line = co_await keys.read_line();       // a typed_line, up to 80 characters
//   const char key = co_await keys.read();
//   ... after device.poll():  keys.serve(text, cable), and keys.resume()
//   ... after a sleep:        keys.rested(now)
//
// **A line is shown while it is typed**, since a terminal shows nothing by itself, and Backspace
// takes the last character back. CR, LF, and CR LF end it. An empty line is one too. Other control
// characters, NUL and the arrow keys are nothing. Bytes from 0x80 on are taken as they are: whether
// they are good UTF-8 is not looked at, and Backspace takes a whole character. A longer line than
// `typed_line` holds is dropped to its end, and the terminal is told at once; the read goes on.
// read() shows nothing. It gives each byte but NUL, an arrow key as its three, and Enter as '\n'.
//
// **A line is given whole or not at all.** When anything of it is lost, the rest up to its Enter
// goes too. Only that Enter, or a port that closes, ends this: what comes then begins anew. A port
// that is opened once more while it is open (another program beside the terminal) ends no line.
//
// **Nothing is lost without a word.** What the program has not read yet waits in the computer, for
// `patience` after the last read ended, or while another task computes and this one waits: a
// program computes, and asks again. After that, and before the first read, what comes is thrown
// away, for a computer waits up to 30 s with the end of a terminal whose text nobody took (Linux).
// The next read tells the terminal. A read that is stopped or destroyed keeps what was typed of its
// line for the next read_line(). The beginning of a line whose port closes goes without a word: who
// typed it is not there any more.
//
// **A port that sends back what it gets** (Linux, before a terminal has switched its echo off)
// would give the program its own words as commands, and what is shown here would go in circles. So
// each opening begins with serial.hpp's question, and nothing is given before its answer. Until its
// echo has come, or nothing has for `answered_within`, all that comes waits here, neither shown nor
// given. After an echo it is thrown away, and so is all else until the port is opened again; the
// terminal is told. Without one it counts. An echo that comes later than that is still known, until
// a line has ended after that time: from then on somebody types, and the two characters mean
// nothing.
//
// **An echo may also come on while the port is open**, and nothing tells the board. So a line that
// the board itself has said within the last quarter to half a second is not given at once: the
// question goes out again, and the line is given when it has no echo. Somebody who types the
// board's own sentence right after it waits 110 ms. Only a line that ends with CR LF, as the
// board's do, can be one: Enter in most terminals is a CR alone, and a script's line ends with an
// LF. For 20 ms after a text the reader waits for the rest of a key or a line, to tell which it is.
//
// Where not all can wait for an answer, because more comes than there is room for, each line is
// looked at alone: what may be the board's is thrown away, and told; the rest is given.
//
// What this cannot see:
// - An echo that is later than these times. It may be given, and answered, once for each time that
//   it comes; and of the question, once it comes, the board knows it.
// - An echo that comes on while somebody types: the letters of that line, and its Enter, may come
//   double, and a line of less than eight characters may be given twice. Of a paste whose lines end
//   with CR LF, and of which more than `serial::kept` was shown, lines may be given twice.
// - `stty -hupcl`, and a computer without DTR: a program may leave in the middle of a line, and
//   what the next one types goes on with it.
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
  // The last character: of UTF-8 all its bytes, and of what is none, one. False: there was none.
  bool take_back() noexcept {
    if (size_ == 0)
      return false;
    const auto byte = [this](std::size_t back) {
      return static_cast<unsigned char>(text_[size_ - back]);
    };
    std::size_t much = 1;
    while (much < 4 && much < size_ && (byte(much) & 0xc0) == 0x80)
      ++much;
    const unsigned char first = byte(much);
    const std::size_t whole = first >= 0xf0 ? 4 : first >= 0xe0 ? 3 : first >= 0xc0 ? 2 : 1;
    if (much > whole)
      much = 1;
    for (; much != 0; --much)
      text_[--size_] = '\0';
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
  // Then the computer may still hold some of it. A pause of so long is the end of that.
  static constexpr time::duration backlog_ends = time::milliseconds(50);
  // The longest time between two characters that wait here, however much the program says.
  static constexpr time::duration slowest = time::milliseconds(20);
  // What one key sends comes at once: after so long the Esc key was pressed, and then another.
  static constexpr time::duration within_a_key = time::milliseconds(50);
  // An answer that has not begun so long after the computer took the question is none, for now.
  static constexpr time::duration answered_within = time::milliseconds(100);
  // But while more comes without such a pause, the answer may be behind it.
  static constexpr time::duration answer_pause = time::milliseconds(20);
  // The same for a computer that does not take the question, in an opening in which the board has
  // said nothing: nothing can have come back.
  static constexpr time::duration asked_within = time::seconds(1);
  // A line that went out may come back for so long, and up to twice that; longer, when something
  // else came meanwhile that may hide it.
  static constexpr time::duration comes_back_within = time::milliseconds(250);

  // The await of one read. `What` is typed_line or char; with a token it gives an optional, empty
  // when it was stopped.
  template <class What, bool Stops>
  class reading;

  constexpr typing() noexcept : listener{.told = &hear} {}
  typing(const typing&) = delete;
  typing& operator=(const typing&) = delete;
  // The tasks end first.
  ~typing() { VTR_ASSERT(waiter_ == nullptr && ended_ == nullptr); }

  // The next line, and the next key. Panics when another task waits in either, unless that one was
  // stopped.
  [[nodiscard]] reading<typed_line, false> read_line() noexcept;
  [[nodiscard]] reading<typed_line, true> read_line(io::cancel_token stop) noexcept;
  [[nodiscard]] reading<char, false> read() noexcept;
  [[nodiscard]] reading<char, true> read(io::cancel_token stop) noexcept;

  // For the part of the board, after each device::poll(): takes what came to `text`, a serial, and
  // shows it there. True when the device wants to be polled again for it.
  bool serve(auto& text, auto& cable) noexcept;
  // And after each sleep of the processor, for a read that waits: the time until `now` was none in
  // which the program computed. What such a read finds more than `patience` later is as old as it
  // may be, and thrown away.
  void rested(time::instant now) noexcept {
    if (reads_)
      wanted_until_ = now + patience;
  }
  // Resumes a task whose read has ended, if there is one. From the program's loop only.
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
    waiter* next = nullptr;     // of those that have ended
    char key = '\0';
    bool done = false;
    bool canceled = false; // set by the token's callback
  };
  // What is known of the line that is coming. `cut`: something of it is lost. `refused`: it was too
  // long, and the terminal was told.
  enum class part : std::uint8_t { whole, cut, refused };
  // Within an escape sequence, as an arrow key sends it. `words`: up to a BEL.
  enum class escape : std::uint8_t { none, begun, bracket, one_more, words };
  // A port was closed at this place: what came until then is another program's.
  struct border {
    bool here = false;
    bool deaf = false; // that port sent back what it got
    bool echo = false; // the echo of its question may be in it
    bool lost = false; // the end of it was lost in a reset
  };
  // The last question. While it is open, an echo may still come; while it is also not quiet, all
  // that comes may be one. `after_text`: other text may have gone out before it.
  struct asking {
    bool open = false, quiet = false, after_text = false;
    bool counted = false; // it is quiet, and before_ was set then
    // It was asked because of what is here, or before all else in this opening, and nobody has set
    // the port up since. Else what is here may be of a time in which the port did send back what it
    // got.
    bool vouches = false;
    // Words that the board has said have come while nobody has answered yet: when there is no more
    // room to wait, all goes.
    bool suspects = false;
    // While it waited, lines went that may have been the board's: the echo may have come on after
    // the port had read the question, so that silence is no answer.
    bool stale = false;
    // It was asked once more in the middle of a long paste: only its echo counts, and until a
    // pause.
    bool aside = false;
  };
  // What the board has said, as long as it may come back from a port whose echo was switched on
  // while it was open.
  struct own_words {
    bool here = false;
    // The text from `old` on may come back. Each comes_back_within, if nothing has come that may
    // hide it, `old` moves up to where `newer` was, and that to the end.
    std::uint32_t old = 0, newer = 0;
    // Words went out since then of which the text here is not kept: any line may be one.
    bool old_unknown = false, newer_unknown = false;
    // Since `newer` not all was a paste whose lines end as the board's do: the program said
    // something, or a line ended with CR or LF alone. Such a paste may be longer than what is kept.
    bool other = false;
    bool found = false; // the line that was looked at last is one of them, as far as they are kept
    time::instant moved_at{};
    detail::progress seen{}; // at the last look
  };
  // Linux sends a control character back as '^' and a letter.
  static constexpr std::string_view question_shown = "^A^B";

  static void hear(detail::listener& who, sign what, time::instant now) noexcept;
  void make_place() noexcept;
  void forget(const waiter& who) noexcept;
  void mark_border() noexcept;
  [[nodiscard]] bool echo_may_come() const noexcept;
  // What waits here for the question's echo to go on; not what is typed.
  [[nodiscard]] std::size_t hidden() const noexcept {
    return echo_may_come() || (border_.here && border_.echo) ? echoed_ : 0;
  }
  void ask(time::instant now, bool after_text) noexcept;
  void ask_about_this(time::instant now) noexcept; // about what is here
  // The next character, which is not here any more.
  char use() noexcept {
    sure_ = static_cast<std::uint8_t>(sure_ - (sure_ != 0 ? 1 : 0));
    return came_[at_++];
  }
  void see_what_was_said(auto& text) noexcept;
  void forget_words(auto& text, std::uint32_t place) noexcept;
  // What comes next: it was typed, or it may be the board's own words, and typed_ is its length; or
  // it is too little to tell.
  enum class whose : std::uint8_t { typed, own, wait };
  whose tell_whose(auto& text) noexcept;
  void see_whether_quiet(auto& text) noexcept;
  void begin(auto& text) noexcept;
  void begin_late(auto& text) noexcept;
  bool take(auto& text, auto& cable) noexcept;
  void look_for_echo(auto& text, std::size_t from) noexcept;
  void sends_back(auto& text) noexcept;
  bool step(auto& text) noexcept;
  void pass_border(auto& text) noexcept;
  bool throw_away(auto& text) noexcept;
  void cut(auto& text) noexcept;
  void lose(char c) noexcept;
  void give(auto& text, char c, bool fresh) noexcept;
  void edit(auto& text, char c, bool fresh) noexcept;
  bool in_escape(char c) noexcept;
  void end(bool fresh) noexcept;
  void drop_line(auto& text) noexcept;
  void tell(auto& text, std::string_view what) noexcept;
  [[nodiscard]] std::size_t left() const noexcept { return size_ - at_; }

  waiter* waiter_ = nullptr;     // the read that goes on
  waiter* ended_ = nullptr;      // those whose tasks have not been resumed yet
  time::instant wanted_until_{}; // without a read what comes is kept until then
  time::instant asked_at_{};     // when the question was to be asked, or was taken
  time::instant came_at_{};      // the last packet
  time::instant given_at_{};     // the last character that was used
  // The border behind what is here, and the one behind the packet that waits.
  border border_{}, next_border_{};
  asking asked_{};
  own_words own_{};
  bool begins_ = false;  // a read has begun since the last serve()
  bool reads_ = false;   // one went on when that ended
  bool backlog_ = false; // what comes is older than `patience`
  bool heard_ = false;   // `text` tells of what happens
  bool open_ = false;    // somebody has the port open, as far as it was told
  // This opening's port sends back what it gets. While the question is open too, it is asked again.
  bool deaf_ = false;
  bool dropped_ = false; // since then something was thrown away
  // What came and is not used: from at_ to size_. Room for a packet beside as much again.
  std::array<char, 2 * packet_bytes> came_{};
  std::uint8_t at_ = 0, size_ = 0;
  std::uint8_t echoed_ = 0; // the last characters of it that may begin the question's echo
  std::uint8_t before_ = 0; // the first ones, that came before the question was quiet
  std::uint8_t sure_ = 0;   // the first ones, that were here when the last question was asked
  std::uint8_t typed_ = 0;  // the first ones, that are known not to be the board's
  // The next one came after a pause, or behind the board's own words or a line that ended
  // otherwise.
  bool begins_anew_ = true;
  bool lost_ = false; // something was thrown away, and nobody was told
  part part_ = part::whole;
  bool skipped_ = false;  // characters of a line that is cut went since that was told
  bool after_cr_ = false; // an LF now belongs to the CR before it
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
  ~reading() { from_->forget(*this); }

  // Awaited once more, it is another read.
  bool await_ready() noexcept {
    from_->make_place();
    if (from_->waiter_ != nullptr)
      vtr::panic("usb text: two tasks read what is typed: let one read, and tell the other");
    this->done = false;
    this->canceled = stop_.requested();
    return this->canceled;
  }
  void await_suspend(std::coroutine_handle<> who) noexcept {
    this->task = who;
    from_->waiter_ = this;
    from_->begins_ = true;
    if constexpr (Stops) {
      told_.whom = this;
      (void)stop_.register_callback(told_, [](io::cancel_registration* self) noexcept {
        static_cast<told*>(self)->whom->canceled = true;
      });
    }
  }
  std::conditional_t<Stops, std::optional<What>, What> await_resume() noexcept {
    if constexpr (Stops) {
      told_.unregister();
      if (!this->done)
        return std::nullopt;
    }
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
