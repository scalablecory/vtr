// A design as the last part of an address, after the '#':
//
//   seed=6d28d9&harmony=triad&contrast=high&dark.accent=8044f2&leave=accent.danger&made=7d9e8796
//
// A link is a stranger's text. read_link takes exactly what write_link can give, in any order,
// and refuses the rest whole: half of a theme would look like the theme that was sent.
//
//   seed=COLOR           first, and the one part that has to be there: six digits, or finer or
//                        beyond sRGB, oklch-0.70165-0.22602-158.12
//   second=COLOR         a second color, or
//   harmony=NAME         one found from the first: analogous, triad, split (the usual), opposite
//   third=found          a third color: the harmony's other one, or beside a second color the one
//                        farthest from both; never with harmony=opposite, which has none
//   third=COLOR          or one of its own
//   contrast=high
//   light.ROLE=COLOR     a given color, in one form; dark.ROLE; both.ROLE
//   leave=ROLE.ROLE      a pair that is not checked
//   series=2 to 8        the colors of a chart
//   pin=1                the snippet has the fingerprint
//   css=oklch            the style sheet has the colors as they were before they were rounded
//   pixel=no             the sheet of a wide theme goes without the pixel that Edge needs
//   hdr=rec2020          its colors for Rec. 2020 go to HDR screens with P3, too
//   made=XXXXXXXX      the fingerprint of the seeds when the link was made
#pragma once

#include <cstdint>
#include <optional>
#include <string_view>

#include <vtr/theme/finding.hpp>

#include "design.hpp"

namespace studio {

// Room for the longest link: every list of a recipe full.
using link_text = theme::bounded_text<8192>;

// The link of a design. `made` is theme::fingerprint(what.look).
[[nodiscard]] link_text write_link(const design& what, std::uint32_t made) noexcept;

struct linked {
  design what;
  std::uint32_t made = 0; // 0 when the link does not say
};
[[nodiscard]] std::optional<linked> read_link(std::string_view text) noexcept;

// Puts one part, "key=value", in a design that has a seed. False for one that write_link would
// not write there, a second one of a kind included; `to` is then of no use.
bool take_part(linked& to, std::string_view part) noexcept;
// Whether a pair names the chart's set, and there is none: no link and no snippet says that.
[[nodiscard]] bool leaves_no_set(const design& what) noexcept;
// Whether a third color is to be found where the harmony has none, and whether a color or a pair
// names a role of the third while there is none: no link and no snippet says these either.
[[nodiscard]] bool finds_no_third(const design& what) noexcept;
[[nodiscard]] bool names_no_third(const design& what) noexcept;

// Takes one part of a design back: "dark.accent", "leave=accent.danger", "second", "harmony",
// "third", "contrast", "series" or "pin", as a line of the snippet names it. False when it is not
// there.
bool undo_part(design& in, std::string_view part) noexcept;

[[nodiscard]] std::string_view name_of(theme::harmony which) noexcept;

} // namespace studio
