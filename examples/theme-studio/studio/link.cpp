#include "link.hpp"

#include <cstddef>
#include <vtr/charconv/hex.hpp>

#include "color_text.hpp"
#include "names.hpp"

namespace studio {

namespace {
constexpr std::string_view harmonies[] = {"analogous", "triad", "split", "opposite"};
constexpr theme::harmony usual_harmony = theme::harmony::split_complement;

void add_code(link_text& out, std::uint32_t code, std::size_t digits) noexcept {
  char buffer[8]{};
  out.add({buffer, vtr::charconv::format_hex(code, buffer, digits)});
}

// The text before the first `mark`, which is taken off `rest` with the mark; all of it when
// there is none.
std::string_view cut(std::string_view& rest, char mark) noexcept {
  const std::size_t at = rest.find(mark);
  const std::string_view out = rest.substr(0, at);
  rest = at == std::string_view::npos ? std::string_view() : rest.substr(at + 1);
  return out;
}

// Exactly `digits` lower-case digits, as write_link writes them.
std::optional<std::uint32_t> read_code(std::string_view text, std::size_t digits) noexcept {
  if (text.size() != digits)
    return std::nullopt;
  for (const char c : text)
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')))
      return std::nullopt;
  const auto code = vtr::charconv::hex_to_integer<std::uint32_t>(text);
  return code ? std::optional(*code) : std::nullopt;
}

std::optional<where> read_where(std::string_view text) noexcept {
  if (text == "light")
    return where::light;
  if (text == "dark")
    return where::dark;
  if (text == "both")
    return where::both;
  return std::nullopt;
}

// The two roles of "accent.danger"; no names when it is no pair.
struct pair {
  theme::role first{}, second{};
};
theme::role role_named(std::string_view name) noexcept {
  if (name == series.name)
    return series;
  if (const named_role* const known = find_role(name))
    return known->who;
  using namespace theme::roles;
  for (const theme::role& start : {brand, partner, other_partner})
    if (name == start.name)
      return start;
  return {};
}
std::optional<pair> read_pair(std::string_view text) noexcept {
  const theme::role first = role_named(cut(text, '.')), second = role_named(text);
  if (first.name.empty() || second.name.empty())
    return std::nullopt;
  return pair{first, second};
}
} // namespace

bool take_part(linked& to, std::string_view part) noexcept {
  design& what = to.what;
  theme::recipe& look = what.look;
  const std::string_view key = cut(part, '='), value = part;
  if (key == "second") {
    const auto color = from_address(value);
    if (!color || look.has_second || look.turn != usual_harmony)
      return false;
    look = look.partner(*color);
    return true;
  }
  if (key == "harmony") {
    if (look.has_second || look.turn != usual_harmony)
      return false;
    for (std::size_t i = 0; i < std::size(harmonies); ++i)
      if (value == harmonies[i])
        look.turn = static_cast<theme::harmony>(i);
    return look.turn != usual_harmony;
  }
  if (key == "third") { // what goes with it is known at the end: the parts have no order
    if (look.third_from != theme::third_color::none)
      return false;
    if (const auto color = from_address(value))
      look = look.third(*color);
    else if (value == "found")
      look = look.third();
    return look.third_from != theme::third_color::none;
  }
  if (key == "contrast") {
    const bool fits = value == "high" && look.wanted != theme::level::high;
    look.wanted = theme::level::high;
    return fits;
  }
  if (key == "series") {
    if (value.size() != 1 || what.charted != 0 || value[0] < '0' + fewest_series ||
        value[0] > '0' + most_series)
      return false;
    chart(what, value[0] - '0');
    return true;
  }
  if (key == "pin") {
    const bool fits = value == "1" && !what.pinned;
    what.pinned = true;
    return fits;
  }
  if (key == "css") {
    const bool fits = value == "oklch" && !what.unrounded;
    what.unrounded = true;
    return fits;
  }
  if (key == "pixel") {
    const bool fits = value == "no" && !what.no_pixel;
    what.no_pixel = true;
    return fits;
  }
  if (key == "hdr") {
    const bool fits = value == "rec2020" && !what.rec2020_on_hdr;
    what.rec2020_on_hdr = true;
    return fits;
  }
  if (key == "made") {
    const auto code = read_code(value, 8);
    if (!code || *code == 0 || to.made != 0)
      return false;
    to.made = *code;
    return true;
  }
  if (key == "leave") {
    const auto named = read_pair(value);
    return named && !look.exempts(named->first, named->second) &&
           leave(what, named->first, named->second);
  }
  std::string_view name = key;
  const auto in = read_where(cut(name, '.'));
  const named_role* const who = find_role(name);
  const auto color = from_address(value);
  if (!in || who == nullptr || !color || look.replacements.count == look.replacements.most)
    return false;
  const bool now[2] = {*in != where::dark, *in != where::light};
  for (const theme::replacement& each : look.replacements)
    if (each.who == who->who && each.in[0] == now[0] && each.in[1] == now[1])
      return false;
  look.replacements.add({who->who, *color, {now[0], now[1]}});
  return true;
}

bool leaves_no_set(const design& what) noexcept {
  if (what.charted != 0)
    return false;
  for (const theme::exemption& each : what.look.exemptions)
    if (each.first == series || each.second == series)
      return true;
  return false;
}

bool finds_no_third(const design& what) noexcept {
  return what.look.third_from == theme::third_color::found && !what.look.has_third();
}

bool names_no_third(const design& what) noexcept {
  if (what.look.has_third())
    return false;
  for (const theme::replacement& each : what.look.replacements)
    if (is_of_third(each.who))
      return true;
  for (const theme::exemption& each : what.look.exemptions)
    if (is_of_third(each.first) || is_of_third(each.second))
      return true;
  return false;
}

std::string_view name_of(theme::harmony which) noexcept {
  return harmonies[static_cast<std::size_t>(which)];
}

link_text write_link(const design& what, std::uint32_t made) noexcept {
  const theme::recipe& look = what.look;
  link_text out;
  out.add("seed=").add(as_address(look.seed));
  if (look.has_second) {
    out.add("&second=").add(as_address(look.second_seed));
  } else if (look.turn != usual_harmony) {
    out.add("&harmony=").add(name_of(look.turn));
  }
  if (look.third_from == theme::third_color::found)
    out.add("&third=found");
  else if (look.third_from == theme::third_color::given)
    out.add("&third=").add(as_address(look.third_seed));
  if (look.wanted == theme::level::high)
    out.add("&contrast=high");
  for (const theme::replacement& each : look.replacements) {
    out.add(!each.in[1] ? "&light." : !each.in[0] ? "&dark." : "&both.");
    out.add(each.who.name).add("=").add(as_address(each.color));
  }
  if (what.charted != 0)
    out.add("&series=").add_number(static_cast<std::uint64_t>(what.charted));
  for (const theme::exemption& each : look.exemptions)
    out.add("&leave=").add(each.first.name).add(".").add(each.second.name);
  if (what.pinned)
    out.add("&pin=1");
  if (what.unrounded)
    out.add("&css=oklch");
  if (what.no_pixel)
    out.add("&pixel=no");
  if (what.rec2020_on_hdr)
    out.add("&hdr=rec2020");
  out.add("&made=");
  add_code(out, made, 8);
  return out;
}

std::optional<linked> read_link(std::string_view text) noexcept {
  if (text.ends_with('&'))
    return std::nullopt;
  std::string_view first = cut(text, '&');
  const std::string_view key = cut(first, '=');
  const auto seed = from_address(first);
  if (key != "seed" || !seed)
    return std::nullopt;
  std::optional<linked> out(std::in_place);
  out->what.look = theme::from(*seed);
  while (!text.empty())
    if (!take_part(*out, cut(text, '&')))
      return std::nullopt;
  if (leaves_no_set(out->what) || finds_no_third(out->what) || names_no_third(out->what))
    return std::nullopt;
  return out;
}

bool undo_part(design& in, std::string_view part) noexcept {
  const design before = in;
  theme::recipe& look = in.look;
  if (part == "second" || part == "harmony") {
    look = look.partner(usual_harmony);
    return before.look.has_second || before.look.turn != usual_harmony;
  }
  if (part == "third")
    return drop_third(in);
  if (part == "contrast") {
    look.wanted = theme::level::standard;
    return before.look.wanted != look.wanted;
  }
  if (part == "series") {
    chart(in, 0);
    return before.charted != 0;
  }
  if (part == "pin") {
    in.pinned = false;
    return before.pinned;
  }
  if (part.starts_with("leave=")) {
    const auto named = read_pair(part.substr(6));
    return named && look_again(in, named->first, named->second);
  }
  const auto form = read_where(cut(part, '.'));
  const named_role* const who = find_role(part);
  if (!form || who == nullptr)
    return false;
  // The line alone: a color for both forms and one for this form are two lines.
  for (int i = 0; i < look.replacements.count; ++i) {
    const theme::replacement& each = look.replacements.items[i];
    if (each.who != who->who || each.in[0] != (*form != where::dark) ||
        each.in[1] != (*form != where::light))
      continue;
    for (int k = i + 1; k < look.replacements.count; ++k)
      look.replacements.items[k - 1] = look.replacements.items[k];
    --look.replacements.count;
    return true;
  }
  return false;
}

} // namespace studio
