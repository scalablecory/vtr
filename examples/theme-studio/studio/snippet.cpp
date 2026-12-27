#include "snippet.hpp"

#include "color_text.hpp"
#include "link.hpp"

namespace studio {

namespace {
// A role as C++ writes it: text-soft is text_soft.
void add_name(snippet_text& out, const theme::role& who) noexcept {
  for (const char c : who.name)
    out.add(c == '-' ? "_" : std::string_view(&c, 1));
}

class lines {
public:
  lines(snippet_text& out, bool parts) noexcept : out_(out), parts_(parts) {}

  // Begins a line that `part` of the design made; none for what is always there.
  snippet_text& next(std::string_view part = {}) noexcept {
    begin();
    if (parts_)
      out_.add(part).add("\t");
    return out_;
  }
  // The same for a given color or a pair, whose part is made of names.
  snippet_text& next(const theme::replacement& each) noexcept {
    begin();
    if (parts_)
      out_.add(form(each)).add(".").add(each.who.name).add("\t");
    return out_;
  }
  snippet_text& next(const theme::exemption& each) noexcept {
    begin();
    if (parts_)
      out_.add("leave=").add(each.first.name).add(".").add(each.second.name).add("\t");
    return out_;
  }
  static std::string_view form(const theme::replacement& each) noexcept {
    return !each.in[1] ? "light" : !each.in[0] ? "dark" : "both";
  }

private:
  void begin() noexcept {
    if (out_.length != 0)
      out_.add("\n");
  }

  snippet_text& out_;
  bool parts_;
};

constexpr std::string_view call = "    .", inner_call = "        .";

std::string_view enumerator(theme::harmony which) noexcept {
  switch (which) {
  case theme::harmony::analogous:
    return "analogous";
  case theme::harmony::triad:
    return "triad";
  case theme::harmony::split_complement:
    return "split_complement";
  case theme::harmony::complement:
    break;
  }
  return "complement";
}
} // namespace

snippet_text write_snippet(const design& what, std::uint32_t made, bool parts) noexcept {
  const theme::recipe& look = what.look;
  snippet_text out;
  lines line(out, parts);
  line.next().add("#include <vtr/theme/checked.hpp>");
  line.next();
  line.next().add("namespace theme = vtr::theme;");
  if (look.replacements.count != 0 || look.exemptions.count != 0 || what.charted != 0)
    line.next().add("using namespace theme::roles;");
  line.next();
  if (what.charted != 0) {
    line.next("series").add("constexpr theme::role_set series{\"series\", ");
    out.add_number(static_cast<std::uint64_t>(what.charted)).add("};");
    line.next();
  }
  line.next("seed").add("constexpr auto look = theme::from(").add(as_code(look.seed));
  out.add(")");
  if (look.has_second)
    line.next("second").add(call).add("partner(").add(as_code(look.second_seed)).add(")");
  else if (look.turn != theme::recipe{}.turn)
    line.next("harmony")
        .add(call)
        .add("partner(theme::harmony::")
        .add(enumerator(look.turn))
        .add(")");
  if (look.third_from != theme::third_color::none) {
    line.next("third").add(call).add("third(");
    if (look.third_from == theme::third_color::given)
      out.add(as_code(look.third_seed));
    out.add(")");
  }
  if (look.wanted == theme::level::high)
    line.next("contrast").add(call).add("contrast(theme::level::high)");
  for (const theme::replacement& each : look.replacements) {
    line.next(each).add(call).add("with(");
    if (!each.in[0] || !each.in[1])
      out.add("theme::").add(lines::form(each)).add(", ");
    add_name(out, each.who);
    out.add(", ").add(as_code(each.color)).add(")");
  }
  if (what.charted != 0) { // the rule of design::built
    line.next("series").add(call).add("add(series, theme::distinct()");
    line.next("series").add(inner_call).add("clear_of({success, warning, danger, info})");
    line.next("series").add(inner_call).add("readable_on(surface, theme::for_marks))");
  }
  for (const theme::exemption& each : look.exemptions) {
    line.next(each).add(call).add("exempt(");
    add_name(out, each.first);
    out.add(", ");
    add_name(out, each.second);
    out.add(")");
  }
  if (what.pinned)
    line.next("pin").add(call).add("expect(").add_code(made, 8).add(")");
  out.add(";");
  line.next().add("constexpr theme::checked<look> colors;\n");
  return out;
}

} // namespace studio
