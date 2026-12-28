// For whoever brings secrets to a system: what calls.hpp promises of a passphrase, over the few
// calls that a system has to give (`console_calls`).
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/secrets/bytes.hpp>
#include <vtr/secrets/error.hpp>

namespace vtr::secrets {

// The most bytes that a passphrase has.
inline constexpr std::size_t most_passphrase = 1024;

// One byte that somebody typed, or why there is none.
struct typed {
  // `end`: the input is over.
  enum class what : std::uint8_t { byte, end, failed } how;
  std::byte value{};
};

// The calls of a system. The bytes are UTF-8.
template <class C>
concept console_calls = requires(C& calls, std::string_view text) {
  { calls.person() } -> std::same_as<bool>; // whether the input is a terminal
  // Stops showing what is typed, gives each key at once and Ctrl-C as a byte, and forgets what was
  // typed before; false, with the terminal as before, when it cannot.
  { calls.hide() } -> std::same_as<bool>;
  { calls.show() } noexcept; // the terminal as it was before hide()
  { calls.read() } -> std::same_as<typed>;
  // Whether something was typed that nobody read yet, or comes within some 50 ms: a paste over a
  // slow line comes in pieces.
  { calls.waiting() } -> std::same_as<bool>;
  { calls.forget() };    // and throws it away
  { calls.say(text) };   // to the person, not to the program's output
  { calls.interrupt() }; // what Ctrl-C does to a program
};

namespace console_steps {

// The line as it is typed. It is erased when it goes.
class line {
public:
  // Adds a byte. Throws: `invalid_argument` for one that is no text, and for one too many.
  void add(std::byte one) {
    if (one < std::byte{0x20} || one == std::byte{0x7f})
      raise<invalid_argument>(error::not_text);
    if (size_ == most_passphrase)
      raise<invalid_argument>(error::answer_too_long);
    room_.data()[size_++] = one;
  }
  // Takes the last letter back, all bytes of it.
  void back() noexcept {
    while (size_ != 0 && (room_.data()[--size_] & std::byte{0xc0}) == std::byte{0x80}) {
    }
  }
  void clear() noexcept { size_ = 0; }
  [[nodiscard]] bool empty() const noexcept { return size_ == 0; }
  [[nodiscard]] bytes take() const { return room_.resized(size_); }

private:
  bytes room_ = bytes(most_passphrase);
  std::size_t size_ = 0;
};

// A terminal that does not show what is typed, until this goes.
template <console_calls C>
class hidden {
public:
  explicit hidden(C& calls) : calls_(calls) {
    if (!calls_.hide())
      raise<io_failure>(error::would_show);
  }
  hidden(const hidden&) = delete;
  hidden& operator=(const hidden&) = delete;
  ~hidden() { calls_.show(); }

private:
  C& calls_;
};

// The next line of an input that is no terminal: a script's, for example.
template <console_calls C>
bytes next_line(C& calls) {
  line words;
  bool any = false;
  bool cr = false; // of a line that ends as Windows' do
  for (;;) {
    const typed next = calls.read();
    if (next.how == typed::what::failed || (next.how == typed::what::end && !any))
      raise<io_failure>(error::no_answer);
    if (next.how == typed::what::end || next.value == std::byte{'\n'})
      return words.take();
    any = true;
    if (cr)
      raise<invalid_argument>(error::not_text);
    if (next.value == std::byte{'\r'})
      cr = true;
    else
      words.add(next.value);
  }
}

// The line that a person types; nothing after Ctrl-C.
template <console_calls C>
std::optional<bytes> typed_line(C& calls, std::string_view prompt) {
  const hidden<C> quiet(calls);
  calls.say(prompt);
  line words;
  try {
    for (;;) {
      const typed next = calls.read();
      const int key = next.how == typed::what::byte ? std::to_integer<int>(next.value) : -1;
      if (key == '\r' || key == '\n') {
        if (calls.waiting()) // no hand is that fast
          raise<invalid_argument>(error::several_lines);
        calls.say("\n");
        return words.take();
      }
      if (key == 0x03) { // Ctrl-C
        calls.say("\n");
        return std::nullopt;
      }
      if (key < 0 || (key == 0x04 && words.empty())) // Ctrl-D
        raise<io_failure>(error::no_answer);
      if (key == 0x7f || key == 0x08)
        words.back();
      else if (key == 0x15) // Ctrl-U
        words.clear();
      else
        words.add(next.value);
    }
  } catch (const invalid_argument&) {
    // The rest of it must not become the answer to the next question, or a command of the shell. It
    // may still be coming, but not for ever: a key may be stuck.
    calls.forget();
    for (int pieces = 0; pieces < 200 && calls.waiting(); ++pieces)
      calls.forget();
    calls.say("\n");
    throw;
  }
}

template <console_calls C>
bytes ask(C& calls, std::string_view prompt) {
  if (!calls.person())
    return next_line(calls);
  if (auto words = typed_line(calls, prompt))
    return std::move(*words);
  calls.interrupt(); // which ends the program, unless it wanted otherwise
  raise<io_failure>(error::no_answer);
}

template <console_calls C>
bytes ask_new(C& calls, std::string_view prompt) {
  if (!calls.person())
    return next_line(calls);
  for (int tries = 0; tries < 3; ++tries) {
    bytes first = ask(calls, prompt);
    if (first.empty()) {
      calls.say("An empty passphrase keeps nobody out.\n");
      continue;
    }
    const bytes again = ask(calls, "The same once more: ");
    if (first.text() == again.text())
      return first;
    calls.say("These two are not the same.\n");
  }
  raise<invalid_argument>(error::not_the_same);
}

} // namespace console_steps

} // namespace vtr::secrets
