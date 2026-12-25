// The colors of one theme: what derive (derive.hpp) makes and check (check.hpp) reads.
//
//   const theme::palette night = theme::derive(look, theme::dark);
//   if (const auto color = night.find(accent))
//     fill(color->pixel<b8g8r8x8>());
#pragma once

#include <cstddef>
#include <optional>
#include <span>

#include <vtr/theme/hex.hpp>
#include <vtr/theme/role.hpp>
#include <vtr/theme/rule.hpp>

namespace vtr::theme {

// Roles and their colors, in the order they were derived; the members of a set lie together.
template <class Color>
struct basic_palette {
  static constexpr int most = 192;

  role who[most]{};
  Color value[most]{};
  int count = 0;
  mode shown = mode::light;
  level wanted = level::standard;
  bool dropped = false; // the recipe has more colors than fit

  // The place of a role, or -1.
  [[nodiscard]] constexpr int index(const role& wanted_role) const noexcept {
    for (int i = 0; i < count; ++i)
      if (who[i].member == wanted_role.member && who[i].name == wanted_role.name)
        return i;
    return -1;
  }
  // The place of what a rule for member `member` of a set means by `name`: the role of that
  // name, or that member of the set of that name; or -1.
  [[nodiscard]] constexpr int index_for(const role& name, int member) const noexcept {
    const int at = index(name);
    return at >= 0 || name.member != role::single ? at : index(role{name.name, member});
  }
  [[nodiscard]] constexpr std::optional<Color> find(const role& wanted_role) const noexcept {
    const int at = index(wanted_role);
    return at < 0 ? std::nullopt : std::optional(value[at]);
  }
  // The colors a name stands for: one for a role, all of them for a set, none for neither.
  [[nodiscard]] constexpr std::span<const Color> all(const role& name) const noexcept {
    if (const int at = index(name); at >= 0)
      return {value + at, 1};
    const int first = index_for(name, 0);
    if (first < 0)
      return {};
    int end = first;
    while (end < count && who[end].name == name.name)
      ++end;
    return {value + first, static_cast<std::size_t>(end - first)};
  }

  // Colors that lie together: `count` of them from `first`.
  struct run {
    int first = 0, count = 0;
  };
  // What a rule asks of a color, it asks to these when it names `name`: that role; of a set,
  // every member, but for member `member` of another set of `size`, its own. None for a name
  // that no color has. A set of categories, which is placed as one, passes no member.
  [[nodiscard]] constexpr run meant(const role& name, int member, int size) const noexcept {
    if (const int at = index(name); at >= 0)
      return {at, 1};
    const int first = name.member == role::single ? index(role{name.name, 0}) : -1;
    if (first < 0)
      return {};
    const int members = static_cast<int>(all(name).size());
    return member >= 0 && members == size ? run{first + member, 1} : run{first, members};
  }
  [[nodiscard]] constexpr std::span<const Color> of(const run& which) const noexcept {
    return {value + which.first, static_cast<std::size_t>(which.count)};
  }
};

// A theme of sRGB colors, the kind that every screen shows.
using palette = basic_palette<hex>;

} // namespace vtr::theme
