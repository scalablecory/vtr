// Fuzzes studio::read_link with the text after an address's '#', which anybody can write: what
// it takes, it writes and reads back unchanged, and every part of it can be taken back. The same
// text also goes to studio::read_color, as if it stood in the color box.
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string_view>

#include "../studio/snippet.hpp"
#include "check_link.hpp"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  const std::string_view text(reinterpret_cast<const char*>(data), size);
  if (!check_link(text).empty() || !check_color(text).empty())
    std::abort();
  const auto read = studio::read_link(text);
  if (!read)
    return 0;
  const auto snippet = studio::write_snippet(read->what, read->made, true);
  if (!snippet.view().ends_with("\tconstexpr theme::checked<look> colors;\n"))
    std::abort(); // cut off
  studio::design left = read->what;
  for (std::string_view rest = snippet.view(); !rest.empty();) {
    const std::string_view line = rest.substr(0, rest.find('\n'));
    rest.remove_prefix(line.size() + 1);
    (void)studio::undo_part(left, line.substr(0, line.find('\t')));
  }
  if (left.look.replacements.count != 0 || left.look.exemptions.count != 0 || left.charted != 0 ||
      left.pinned || left.look.has_second || left.look.third_from != vtr::theme::third_color::none)
    std::abort();
  return 0;
}
