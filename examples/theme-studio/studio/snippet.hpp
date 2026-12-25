// The C++ that declares the theme of a design, a line at a time. The colors that a compiler
// gives it are the ones on the page, to the bit (tests/snippets.txt).
#pragma once

#include <cstdint>

#include <vtr/theme/finding.hpp>

#include "design.hpp"

namespace studio {

// Room for the longest: every list of a recipe full.
using snippet_text = theme::bounded_text<16384>;

// The lines, each ended by '\n'. With `parts`, each begins with the part of the design that it
// writes, as undo_part (link.hpp) takes it, and a tab; "seed" is the one that cannot be taken
// back, and a line that no part made begins with the tab. `made` is the fingerprint of the
// seeds, which only a pinned design writes.
[[nodiscard]] snippet_text write_snippet(const design& what, std::uint32_t made,
                                         bool parts) noexcept;

} // namespace studio
