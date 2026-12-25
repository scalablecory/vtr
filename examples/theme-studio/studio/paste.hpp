// A snippet read back as the design that wrote it: exactly what write_snippet (snippet.hpp)
// can write, however it is spaced, with comments and other includes, and with other names for the
// two constants. It is no reader of C++: anything else is refused with its line and a reason.
//
// The text is a stranger's. A design that comes out of it is one that a link can hold, too: each
// call is taken as a part of a link (link.hpp), by the same rules.
#pragma once

#include <string_view>

#include <vtr/theme/finding.hpp>

#include "link.hpp"

namespace studio {

struct pasted {
  linked read;                  // when `why` is empty
  int line = 0;                 // where the text stops being a snippet, from 1
  theme::bounded_text<200> why; // printable ASCII, whatever the text has
};
[[nodiscard]] pasted read_snippet(std::string_view text) noexcept;

} // namespace studio
