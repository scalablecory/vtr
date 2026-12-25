#include "design.hpp"

namespace studio {

namespace {
using theme::exemption;
using theme::replacement;

// Keeps the items for which `keep` is true, in their order.
template <class List, class Keep>
bool keep_only(List& list, Keep keep) noexcept {
  int kept = 0;
  for (int i = 0; i < list.count; ++i)
    if (keep(list.items[i]))
      list.items[kept++] = list.items[i];
  const bool changed = kept != list.count;
  list.count = kept;
  return changed;
}

bool is_pair(const exemption& each, const theme::role& first, const theme::role& second) noexcept {
  return (each.first == first && each.second == second) ||
         (each.first == second && each.second == first);
}
} // namespace

theme::recipe design::built(int shown) const noexcept {
  using namespace theme::roles;
  const int members = charted != 0 ? charted : shown;
  if (members == 0)
    return look;
  // The snippet writes the same rule (snippet.cpp).
  return look.add(theme::role_set{series.name, members},
                  theme::distinct()
                      .clear_of({success, warning, danger, info})
                      .readable_on(surface, theme::for_marks));
}

bool give(design& to, where in, const theme::role& who, const theme::given_color& color) noexcept {
  auto& list = to.look.replacements;
  const replacement made{who, color, {in != where::dark, in != where::light}};
  const auto is_same_line = [&](const replacement& each) {
    return each.who == who && each.in[0] == made.in[0] && each.in[1] == made.in[1];
  };
  if (in == where::both)
    keep_only(list, [&](const replacement& each) { return each.who != who || is_same_line(each); });
  for (int i = 0; i < list.count; ++i)
    if (is_same_line(list.items[i])) {
      list.items[i] = made; // at its place: a snippet's lines do not jump while one is changed
      return true;
    }
  if (list.count == list.most)
    return false;
  list.add(made);
  return true;
}

bool take_back(design& from, where in, const theme::role& who) noexcept {
  auto& list = from.look.replacements;
  bool found = false;
  // One for this form alone goes first, and what lies under it shows again.
  if (in != where::both)
    found = keep_only(list, [&](const replacement& each) {
      return each.who != who || !each.in[static_cast<int>(in)] || each.in[1 - static_cast<int>(in)];
    });
  if (found)
    return true;
  if (in == where::both)
    return keep_only(list, [&](const replacement& each) { return each.who != who; });
  // The other form keeps the one for both, unless it has one for itself alone.
  const int here = static_cast<int>(in);
  bool other_has_its_own = false;
  for (const replacement& each : list)
    other_has_its_own = other_has_its_own || (each.who == who && !each.in[here]);
  if (other_has_its_own)
    return keep_only(list,
                     [&](const replacement& each) { return each.who != who || !each.in[here]; });
  for (int i = 0; i < list.count; ++i)
    if (list.items[i].who == who && list.items[i].in[here]) {
      list.items[i].in[here] = false;
      return true;
    }
  return false;
}

bool is_given(const design& in, theme::mode shown, const theme::role& who) noexcept {
  return in.look.replacement_of(who, shown) != nullptr;
}

bool leave(design& in, const theme::role& first, const theme::role& second) noexcept {
  if (in.look.exempts(first, second))
    return true;
  if (in.look.exemptions.count == in.look.exemptions.most)
    return false;
  in.look.exemptions.add({first, second});
  return true;
}

bool look_again(design& in, const theme::role& first, const theme::role& second) noexcept {
  return keep_only(in.look.exemptions,
                   [&](const exemption& each) { return !is_pair(each, first, second); });
}

void chart(design& in, int members) noexcept {
  in.charted = members;
  if (members == 0)
    keep_only(in.look.exemptions, [](const exemption& each) {
      return each.first.name != series.name && each.second.name != series.name;
    });
}

} // namespace studio
