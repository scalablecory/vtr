// The steps of console_calls.hpp over a made-up terminal: which keys do what, what is refused, and
// that the terminal is always as it was before.
#include <cstddef>
#include <string>
#include <string_view>
#include <vtr/core/failure.hpp>
#include <vtr/secrets/bytes.hpp>
#include <vtr/secrets/console_calls.hpp>
#include <vtr/secrets/error.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using secrets::error;
using secrets::typed;

namespace {

// Gives the keys of `input` one by one. A '|' in it is a pause: what is before it was all that had
// been typed when the program looked. A '~' is a gap in a paste, after which more comes at once.
struct made_up_console {
  std::string input;
  bool at_terminal = true;
  bool can_hide = true;
  bool breaks = false; // at the end of the input, instead of ending it
  std::size_t at = 0;
  std::string said{};
  int hidden = 0, shown = 0, interrupts = 0;
  bool hidden_now = false;
  bool shown_while_interrupted = false;

  [[nodiscard]] bool person() const { return at_terminal; }
  bool hide() {
    if (!can_hide)
      return false;
    ++hidden;
    hidden_now = true;
    return true;
  }
  void show() noexcept {
    ++shown;
    hidden_now = false;
  }
  typed read() {
    while (at < input.size() && (input[at] == '|' || input[at] == '~'))
      ++at;
    if (at == input.size())
      return {breaks ? typed::what::failed : typed::what::end};
    return {typed::what::byte, static_cast<std::byte>(input[at++])};
  }
  [[nodiscard]] bool waiting() const { return at < input.size() && input[at] != '|'; }
  void forget() {
    if (at < input.size() && input[at] == '~')
      ++at;
    while (waiting() && input[at] != '~')
      ++at;
  }
  void say(std::string_view text) { said += text; }
  void interrupt() {
    ++interrupts;
    shown_while_interrupted = !hidden_now;
  }
};
static_assert(secrets::console_calls<made_up_console>);

enum class form { old, fresh };

std::string answer(made_up_console& console, form which = form::old) {
  try {
    const secrets::bytes words = which == form::fresh
                                     ? secrets::console_steps::ask_new(console, "Words: ")
                                     : secrets::console_steps::ask(console, "Words: ");
    CHECK_EQ(console.hidden, console.shown);
    return "[" + std::string(words.text()) + "]";
  } catch (const failure& e) {
    CHECK(!console.hidden_now);
    CHECK_EQ(console.hidden, console.shown);
    return e.is(error::no_answer)         ? "no answer"
           : e.is(error::would_show)      ? "would show"
           : e.is(error::answer_too_long) ? "too long"
           : e.is(error::not_text)        ? "not text"
           : e.is(error::several_lines)   ? "several lines"
           : e.is(error::not_the_same)    ? "not the same"
                                          : "?";
  }
}
std::string answer(std::string_view typed, form which = form::old) {
  made_up_console console{.input = std::string(typed)};
  return answer(console, which);
}
std::string from_script(std::string_view input, form which = form::old) {
  made_up_console console{.input = std::string(input), .at_terminal = false};
  std::string all = answer(console, which);
  CHECK_EQ(console.said, "");
  CHECK_EQ(console.hidden, 0);
  return all + console.input.substr(console.at);
}

} // namespace

TEST_CASE("secrets console: a line as it is typed, with its mistakes taken back") {
  CHECK_EQ(answer("correct horse\r"), "[correct horse]");
  CHECK_EQ(answer("one\n"), "[one]");
  CHECK_EQ(answer("\r"), "[]");
  CHECK_EQ(answer("abd\x7f"
                  "c\r"),
           "[abc]");
  CHECK_EQ(answer("abd\bc\r"), "[abc]");
  CHECK_EQ(answer("\x7f\x7f"
                  "a\r"),
           "[a]");
  // One key takes back one letter of two, three and four bytes.
  CHECK_EQ(answer("a\xc3\xa9\x7f"
                  "b\r"),
           "[ab]");
  CHECK_EQ(answer("a\xe2\x82\xac\x7f"
                  "b\r"),
           "[ab]");
  CHECK_EQ(answer("a\xf0\x9f\x94\x91\x7f"
                  "b\r"),
           "[ab]");
  CHECK_EQ(answer("wrong\x15right\r"), "[right]"); // Ctrl-U
  CHECK_EQ(answer("gr\xc3\xbc\xc3\x9f"
                  "e\r"),
           "[gr\xc3\xbc\xc3\x9f"
           "e]");
  made_up_console console{.input = "x\r"};
  CHECK_EQ(answer(console), "[x]");
  CHECK_EQ(console.said, "Words: \n");
}

TEST_CASE("secrets console: what is no line of text is refused, never cut") {
  CHECK_EQ(answer("a\tb\r"), "not text");
  CHECK_EQ(answer("a\x1b[A\r"), "not text"); // the arrow up
  CHECK_EQ(answer("a\x1a\r"), "not text");   // Ctrl-Z
  CHECK_EQ(answer("a\x04\r"), "not text");   // Ctrl-D in a line
  CHECK_EQ(answer(std::string(1024, 'a') + "\r"), "[" + std::string(1024, 'a') + "]");
  CHECK_EQ(answer(std::string(1025, 'a') + "\r"), "too long");
  // Several lines of a paste: none of it is an answer to anything.
  made_up_console console{.input = "first\rsecond\r|next\r"};
  CHECK_EQ(answer(console), "several lines");
  CHECK_EQ(answer(console), "[next]");
  made_up_console pieces{.input = "first\r~second\r~third\r|next\r"};
  CHECK_EQ(answer(pieces), "several lines");
  CHECK_EQ(answer(pieces), "[next]");
  // A key that is stuck does not hold the program for ever.
  std::string stuck = "first\r";
  for (int i = 0; i < 1000; ++i)
    stuck += "~x";
  made_up_console key{.input = stuck};
  CHECK_EQ(answer(key), "several lines");
  CHECK(key.at < stuck.size());
  made_up_console arrow{.input = "\x1b[A|next\r"};
  CHECK_EQ(answer(arrow), "not text");
  CHECK_EQ(answer(arrow), "[next]");
}

TEST_CASE("secrets console: nobody answers, or stops the program") {
  CHECK_EQ(answer("\x04"), "no answer");
  CHECK_EQ(answer("ab\x15\x04"), "no answer");
  CHECK_EQ(answer("half"), "no answer"); // the terminal is gone
  made_up_console broken{.input = "half", .breaks = true};
  CHECK_EQ(answer(broken), "no answer");
  made_up_console stopped{.input = "half\x03more\r"};
  CHECK_EQ(answer(stopped), "no answer");
  CHECK_EQ(stopped.interrupts, 1);
  CHECK(stopped.shown_while_interrupted);
  made_up_console open{.input = "seen\r", .can_hide = false};
  CHECK_EQ(answer(open), "would show");
  CHECK_EQ(open.said, "");
  CHECK_EQ(open.at, 0u);
}

TEST_CASE("secrets console: a new one is typed twice") {
  CHECK_EQ(answer("one\r|one\r", form::fresh), "[one]");
  CHECK_EQ(answer("one\r|two\r|three\r|three\r", form::fresh), "[three]");
  CHECK_EQ(answer("\r|one\r|one\r", form::fresh), "[one]");
  CHECK_EQ(answer("a\r|b\r|\r|c\r|d\r|e\r|e\r", form::fresh), "not the same");
  CHECK_EQ(answer("a\r|b\r|a\r|b\r|one\r|one\r", form::fresh), "[one]");
  CHECK_EQ(answer("one\r|\x04", form::fresh), "no answer");
}

TEST_CASE("secrets console: a script gives one line, and keeps the rest") {
  CHECK_EQ(from_script("words\nrest\n"), "[words]rest\n");
  CHECK_EQ(from_script("words\r\nrest"), "[words]rest");
  CHECK_EQ(from_script("words"), "[words]");
  CHECK_EQ(from_script("\nrest"), "[]rest");
  CHECK_EQ(from_script(""), "no answer");
  CHECK_EQ(from_script("words\nrest\n", form::fresh), "[words]rest\n");
  CHECK_EQ(from_script("a\rb\n"), "not text\n");
  CHECK_EQ(from_script("a\tb\n"), "not textb\n");
  CHECK_EQ(from_script(std::string(1025, 'a') + "\n"), "too long\n");
  CHECK_EQ(from_script(std::string(1024, 'a') + "\n"), "[" + std::string(1024, 'a') + "]");
  made_up_console broken{.input = "half", .at_terminal = false, .breaks = true};
  CHECK_EQ(answer(broken), "no answer");
}
