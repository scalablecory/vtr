// Fuzzes what somebody else may have put where a program looks for its secret, and what may be
// typed at it. The first byte chooses. A file: the next bytes say who can use it, how much one read
// gives and which call fails, and the rest is its content; a program reads it or refuses it, and
// never changes it. Keys: a line that is taken is text that came from the input, and the terminal
// always shows again.
#include "../tests/made_up_files.hpp"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vtr/core/failure.hpp>
#include <vtr/secrets/console_calls.hpp>
#include <vtr/secrets/file_calls.hpp>

namespace {

using namespace vtr;
using secrets::known;

void require(bool right) {
  if (!right)
    __builtin_trap();
}

void read_a_file(std::span<const std::uint8_t> in) {
  if (in.size() < 3)
    return;
  const auto said = [&](int shift) { return static_cast<known>(((in[0] >> shift) & 3) % 3); };
  const secrets::rights who{said(0), said(2)};
  secrets::testing::made_up_disk disk;
  disk.folder = said(4);
  const std::string_view content(reinterpret_cast<const char*>(in.data()) + 3, in.size() - 3);
  disk.put("key", content, who);
  disk.most_at_once = std::size_t{1} + in[1] * std::size_t{37};
  disk.fails_at = in[2];
  int drawn = 0;
  const auto draw = [&] {
    ++drawn;
    return secrets::bytes(4);
  };
  const bool open = who.others_can_read == known::yes || who.others_can_write == known::yes;
  try {
    const auto got = secrets::file_steps::read_or_make(disk, "key", draw);
    require(!got.made && got.content.text() == content && !content.empty() &&
            disk.folder != known::yes && (!open || disk.fails_at != 0));
  } catch (const failure& e) {
    require(
        e.is(secrets::error::cannot_read) || e.is(secrets::error::perhaps_lost) ? disk.fails_at != 0
        : e.is(secrets::error::folder_is_open) ? disk.folder == known::yes
        : e.is(secrets::error::others_can_use) ? open
                                               : e.is(secrets::error::empty) && content.empty());
  }
  require(drawn == 0 && disk.names.size() == 1 && disk.text("key") == content);
}

struct keys {
  std::string_view input;
  bool terminal;
  std::size_t at = 0;
  bool hidden = false;
  bool person() const { return terminal; }
  bool hide() { return hidden = true; }
  void show() noexcept { hidden = false; }
  secrets::typed read() {
    if (at == input.size())
      return {secrets::typed::what::end};
    return {secrets::typed::what::byte, static_cast<std::byte>(input[at++])};
  }
  bool waiting() const { return at < input.size() && input[at] != '|'; }
  void forget() { at = std::min(input.find('|', at), input.size()); }
  void say(std::string_view) {}
  void interrupt() { require(!hidden); }
};

void type(std::string_view in, bool terminal, bool twice) {
  keys calls{.input = in, .terminal = terminal};
  try {
    const secrets::bytes words =
        twice ? secrets::console_steps::ask_new(calls, "") : secrets::console_steps::ask(calls, "");
    require(words.size() <= secrets::most_passphrase);
    require(std::ranges::none_of(
        words.text(), [](char c) { return static_cast<unsigned char>(c) < 0x20 || c == 0x7f; }));
    if (!terminal)
      require(in.starts_with(words.text()));
  } catch (const failure&) {
    // Every refusal is right for something; which one is for the tests.
  }
  require(!calls.hidden);
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size == 0)
    return 0;
  const std::span<const std::uint8_t> rest(data + 1, size - 1);
  if (data[0] % 4 == 0)
    read_a_file(rest);
  else
    type({reinterpret_cast<const char*>(rest.data()), rest.size()}, data[0] % 4 != 1,
         data[0] % 4 == 3);
  return 0;
}
