#include "notes.hpp"

#include <string_view>

#include "names.hpp"

namespace studio {

namespace {
using theme::finding;
using theme::role;
using kind = finding::kind;
namespace roles = theme::roles;

// A role inside a sentence.
sentence& add_role(sentence& out, const role& who) noexcept {
  if (who.name == series.name) {
    out.add(who.member < 0 ? "the chart's colors" : "chart color ");
    return who.member < 0 ? out : out.add_number(static_cast<std::uint64_t>(who.member) + 1);
  }
  if (const named_role* const known = find_role(who.name))
    return out.add(known->inside);
  return out.add(who == roles::brand     ? "your color"
                 : who == roles::partner ? "your second color"
                                         : who.name);
}

constexpr std::string_view person(theme::vision who) noexcept {
  switch (who) {
  case theme::vision::protan:
    return " to a red-blind person";
  case theme::vision::deutan:
    return " to a green-blind person";
  case theme::vision::tritan:
    return " to a blue-blind person";
  case theme::vision::normal:
    break;
  }
  return "";
}

// The first letter as a sentence begins.
sentence begun(sentence out) noexcept {
  if (out.length != 0 && out.text[0] >= 'a' && out.text[0] <= 'z')
    out.text[0] = static_cast<char>(out.text[0] - 'a' + 'A');
  return out;
}

bool is_surface(const role& who) noexcept {
  return who == roles::ground || who == roles::surface || who == roles::raised;
}

weight weight_of(const finding& what) noexcept {
  switch (what.what) {
  case kind::faint:
  case kind::wordless:
    return weight::worth_knowing; // the library has found a way already
  case kind::alike:
  case kind::meaning:
    return what.first.name == series.name ? weight::worth_knowing : weight::remark;
  default:
    return weight::remark;
  }
}

// The remarks that are about one role and name the worst of its partners.
bool is_about(const finding& each, const finding& of) noexcept {
  return each.what == of.what && each.first == of.first;
}

// The most chart colors, fewer than the design has, of which the library has nothing to say in
// either form; 0 when there is no such number.
int most_clear(design trial) noexcept {
  for (int members = trial.charted - 1; members >= fewest_series; --members) {
    chart(trial, members);
    const theme::recipe whole = trial.built();
    const theme::by_mode<theme::palette> colors = theme::derive(whole);
    bool clear = true;
    for (const theme::mode shown : {theme::light, theme::dark}) {
      for (const finding& each : theme::check(whole, colors[shown]))
        clear = clear && each.first.name != series.name;
      for (const finding& each : theme::remarks(whole, colors[shown]))
        clear = clear && each.first.name != series.name;
    }
    if (clear)
      return members;
  }
  return 0;
}

// The name alone for a member of the chart's set: a set is left as one.
role left_as(const role& who) noexcept { return who.name == series.name ? series : who; }
} // namespace

note_list find_notes(const theme::recipe& whole,
                     const theme::by_mode<theme::palette>& colors) noexcept {
  note_list out;
  for (const theme::mode shown : {theme::light, theme::dark})
    for (const finding& each : theme::check(whole, colors[shown]))
      out.add({shown, weight::fault, each});
  for (const weight now : {weight::remark, weight::worth_knowing})
    for (const theme::mode shown : {theme::light, theme::dark})
      for (const finding& each : theme::remarks(whole, colors[shown]))
        if (weight_of(each) == now)
          out.add({shown, now, each});
  return out;
}

sentence say(const note& what) noexcept {
  const finding& found = what.found;
  sentence out;
  add_role(out, found.first);
  switch (found.what) {
  case kind::contrast:
    out.add(" is hard to read on ");
    break;
  case kind::blends:
    out.add(" is hard to see on ");
    break;
  case kind::unseen:
    out.add(" is lost on ");
    break;
  case kind::order:
    out = {};
    add_role(out, found.second).add(" is darker than what lies behind it, ");
    return begun(add_role(out, found.first).add("."));
  case kind::close:
    add_role(out.add(" and "), found.second);
    return begun(out.add(" have nearly the same color."));
  case kind::apart:
  case kind::alike:
    add_role(out.add(" and "), found.second);
    return begun(out.add(" look alike").add(person(found.who)).add("."));
  case kind::crowded:
    add_role(out.add(" and "), found.second);
    return begun(out.add(" are one color: the chart has more colors than there is room for."));
  case kind::meaning:
    add_role(out.add(" looks like "), found.second);
    return begun(out.add(", which means something."));
  case kind::still:
    return begun(out.add(" looks as it did before."));
  case kind::faint:
    return begun(out.add(" is a shade of your color, which would get lost here."));
  case kind::wordless:
    return begun(out.add(" is a shade of your color, on which nobody could read text."));
  default: // the studio makes no such recipe; the library's words are better than none
    out = {};
    return out.add(theme::describe(found).view());
  }
  return begun(add_role(out, found.second).add("."));
}

sentence numbers(const note& what) noexcept {
  const finding& found = what.found;
  sentence out;
  switch (found.what) {
  case kind::contrast:
  case kind::blends:
    out.add("Contrast ").add_decimal(found.got).add(". It needs ");
    return out.add_decimal(found.needed, 1).add(".");
  case kind::unseen:
  case kind::apart:
  case kind::alike:
    out.add("Difference ").add_decimal(found.got, 3);
    out.add(found.what == kind::alike ? ". Better is " : ". It needs ");
    out.add_decimal(found.needed, 3).add(".");
    if (found.what == kind::alike)
      out.add(found.first.name == series.name ? " The labels in the chart help."
                                              : " A word or an icon helps, too.");
    return out;
  case kind::close:
    return out.add("Give one of them an icon or an outline, or move one.");
  default:
    return out;
  }
}

way_list ways_out(const design& what, const theme::recipe& whole, const note& of) noexcept {
  way_list out;
  const finding& found = of.found;
  const theme::palette colors = theme::derive(whole, of.shown);
  const bool fault = of.matters == weight::fault;

  if (found.what == kind::faint || found.what == kind::wordless) {
    const theme::recipe trial = whole.instead(of.shown, found.first, found.second_color);
    if (theme::check(trial, theme::derive(trial, of.shown)).ok())
      out.add({way::kind::exact, found.first, found.second_color});
  } else {
    constexpr double far = 0.35; // black for white is no shade that somebody wants
    for (const role& who : {found.first, found.second}) {
      const bool given = is_given(what, of.shown, who);
      if (find_role(who.name) == nullptr || (is_surface(who) && !given))
        continue;
      // A color that the person gave can have broken more than this pair.
      const auto better = fault && given ? theme::repair(whole, of.shown, who)
                                         : theme::repair(whole, of.shown, who, found);
      if (!better || better->moved > far)
        continue;
      const double before = theme::tone_of(*colors.find(who))[0];
      out.add({way::kind::shade, who, better->value, better->moved,
               theme::tone_of(better->value)[0] > before});
    }
    if (out.count == 2 && out.items[1].moved < out.items[0].moved) {
      const way nearer = out.items[1];
      out.items[1] = out.items[0];
      out.items[0] = nearer;
    }
  }
  for (const role& who : {found.first, found.second})
    if (is_given(what, of.shown, who))
      out.add({way::kind::back, who});
  if (found.first.name == series.name && what.charted != 0)
    if (const int members = most_clear(what); members != 0)
      out.add({.what = way::kind::fewer, .who = series, .members = members});
  out.add({way::kind::leave, found.first});
  return out;
}

sentence say(const way& out) noexcept {
  sentence words;
  switch (out.what) {
  case way::kind::shade: {
    constexpr double little = 0.06, visible = 0.15;
    add_role(words.add("Make "), out.who);
    words.add(out.moved < little ? " a little" : out.moved < visible ? "" : " much");
    return words.add(out.lighter ? " lighter" : " darker");
  }
  case way::kind::exact:
    return words.add("Use exactly my color");
  case way::kind::back:
    return add_role(words.add("Take back the color of "), out.who);
  case way::kind::fewer:
    words.add("Use ").add_number(static_cast<std::uint64_t>(out.members));
    return words.add(" chart colors, which everyone can tell apart");
  case way::kind::leave:
    break;
  }
  return words.add("Leave it as it is");
}

sample show(const note& what, const theme::palette& colors) noexcept {
  const finding& found = what.found;
  const theme::hex text = colors.find(roles::text).value_or(theme::hex{});
  sample out{.front = colors.find(found.first).value_or(found.first_color),
             .behind = colors.find(found.second).value_or(found.second_color),
             .on_front = text};
  if (found.what == kind::contrast)
    out.drawn = sample::kind::text;
  if (found.what != kind::blends && found.what != kind::unseen)
    return out;
  out.drawn = sample::kind::button;
  constexpr std::string_view on = "on-";
  for (int i = 0; i < colors.count; ++i)
    if (const std::string_view name = colors.who[i].name;
        name.starts_with(on) && name.substr(on.size()) == found.first.name)
      out.on_front = colors.value[i];
  return out;
}

bool take(design& what, const note& of, const way& out) noexcept {
  const finding& found = of.found;
  switch (out.what) {
  case way::kind::shade:
  case way::kind::exact:
    return give(what, only(of.shown), out.who, out.color);
  case way::kind::back:
    return take_back(what, only(of.shown), out.who);
  case way::kind::fewer:
    chart(what, out.members);
    return true;
  case way::kind::leave:
    break;
  }
  if (of.matters == weight::fault || found.what != kind::blends)
    return leave(what, left_as(found.first), left_as(found.second));
  // A button that is hard to see on one surface can be so on the next, and the remark names the
  // worst alone.
  constexpr int surfaces = 3;
  for (int asked = 0; asked < surfaces; ++asked) {
    const theme::recipe whole = what.built();
    const theme::report left = theme::remarks(whole, theme::derive(whole, of.shown));
    const finding* worst = nullptr;
    for (const finding& each : left)
      if (is_about(each, found))
        worst = &each;
    if (worst == nullptr)
      return true;
    if (!leave(what, worst->first, worst->second))
      return false;
  }
  return true;
}

} // namespace studio
