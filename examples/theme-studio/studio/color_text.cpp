#include "color_text.hpp"

#include <array>
#include <cstddef>
#include <cstdint>

#include <vtr/charconv/floating.hpp>
#include <vtr/charconv/hex.hpp>
#include <vtr/color/hex.hpp>
#include <vtr/fmath/fmath.hpp>

namespace studio {

namespace {
namespace color = vtr::color;
using theme::given_color;

// Takes a text apart from its start.
class reader {
public:
  explicit reader(std::string_view text) noexcept : rest_(text) { skip(); }

  [[nodiscard]] bool ended() const noexcept { return rest_.empty(); }
  // Takes `word`, in lower case here, however the text has it.
  bool eat(std::string_view word) noexcept {
    if (rest_.size() < word.size())
      return false;
    for (std::size_t i = 0; i < word.size(); ++i) {
      const char c = rest_[i];
      if ((c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c) != word[i])
        return false;
    }
    take(word.size());
    skip();
    return true;
  }
  // Exactly six digits, after 0x when `prefixed`.
  std::optional<std::uint32_t> six_digits(bool prefixed) noexcept {
    if (prefixed && !eat("0x"))
      return std::nullopt;
    const std::string_view digits = rest_.substr(0, 6);
    const auto code = vtr::charconv::hex_to_integer<std::uint32_t>(digits);
    if (digits.size() != 6 || !code)
      return std::nullopt;
    take(6);
    skip();
    return *code;
  }
  // A number, or a percentage of `whole`.
  std::optional<double> number(double whole) noexcept {
    std::size_t length = 0;
    const auto is_part = [&](char c) {
      return (c >= '0' && c <= '9') || c == '.' || (c == '-' && length == 0);
    };
    while (length < rest_.size() && is_part(rest_[length]))
      ++length;
    const auto value = vtr::charconv::to_double(rest_.substr(0, length));
    constexpr double most = 1000; // more than any part of a color
    if (!value || *value > most || *value < -most)
      return std::nullopt;
    take(length);
    const bool share = !rest_.empty() && rest_[0] == '%';
    if (share)
      take(1);
    skip();
    return share ? *value * whole / 100 : *value;
  }

private:
  void take(std::size_t length) noexcept { rest_.remove_prefix(length); }
  void skip() noexcept {
    while (!rest_.empty() && (rest_[0] == ' ' || rest_[0] == '\t' || rest_[0] == '\n'))
      rest_.remove_prefix(1);
  }
  std::string_view rest_;
};

using three = std::array<double, 3>;
// Three numbers to the closing bracket, with a comma between two of them when `commas`.
std::optional<three> read_three(reader& from, bool commas, const double (&whole)[3]) noexcept {
  three out{};
  for (int i = 0; i < 3; ++i) {
    const auto value = from.number(whole[i]);
    if (!value || (commas && i < 2 && !from.eat(",")))
      return std::nullopt;
    out[i] = *value;
  }
  return from.eat(")") && from.ended() ? std::optional(out) : std::nullopt;
}

template <class Space>
given_color of(const three& part) noexcept {
  return color::color<Space, double>{part[0], part[1], part[2]};
}
given_color rec2020_of(const three& part, rec2020_curve curve) noexcept {
  if (curve == rec2020_curve::camera)
    return of<color::rec2020>(part);
  three light{};
  for (int i = 0; i < 3; ++i)
    light[i] = part[i] <= 0 ? 0 : vtr::fmath::pow(part[i], 2.4);
  return of<color::rec2020_linear>(light);
}

std::optional<given_color> read_any(std::string_view text, rec2020_curve curve) noexcept {
  constexpr double shares[3] = {1, 1, 1}, oklch[3] = {1, 0.4, 360};
  reader from(text);
  const bool code = from.eat("theme::");
  if (from.eat("oklch(")) {
    const auto part = read_three(from, code, oklch);
    if (!part)
      return std::nullopt;
    return theme::oklch((*part)[0], (*part)[1], (*part)[2]);
  }
  if (from.eat("color(")) {
    const bool p3 = from.eat("display-p3 "), wide = !p3 && from.eat("rec2020 ");
    if (code || (!p3 && !wide && !from.eat("srgb ")))
      return std::nullopt;
    const auto part = read_three(from, false, shares);
    if (!part)
      return std::nullopt;
    return p3     ? of<color::display_p3>(*part)
           : wide ? rec2020_of(*part, curve)
                  : of<color::srgb>(*part);
  }
  const bool p3 = from.eat(code ? "p3(" : "p3 "),
             wide = !p3 && from.eat(code ? "rec2020(" : "rec2020 ");
  if (p3 || wide) {
    if (!code)
      (void)from.eat("#");
    const auto digits = from.six_digits(code);
    if (!digits || (code && !from.eat(")")) || !from.ended())
      return std::nullopt;
    return p3 ? theme::p3(*digits) : theme::rec2020(*digits);
  }
  const auto digits = from.six_digits(true);
  return !code && digits && from.ended() ? std::optional<given_color>(*digits) : std::nullopt;
}
} // namespace

std::optional<given_color> read_color(std::string_view text, rec2020_curve curve) noexcept {
  while (!text.empty() && text.front() == ' ')
    text.remove_prefix(1);
  while (!text.empty() && text.back() == ' ')
    text.remove_suffix(1);
  if (const auto code = color::parse_hex_code(text))
    return given_color(*code);
  const auto out = read_any(text, curve);
  return out && out->widest != theme::gamut::none ? out : std::nullopt;
}

theme::bounded_text<32> as_address(const given_color& value) noexcept {
  theme::bounded_text<32> out;
  if (!value.fine)
    return out.add(value.value.css().view().substr(1));
  value.exact.write(out.add("oklch-"), "-");
  return out;
}

std::optional<given_color> from_address(std::string_view text) noexcept {
  constexpr std::string_view fine = "oklch-";
  std::optional<given_color> out;
  if (text.starts_with(fine)) {
    reader from(text.substr(fine.size()));
    three part{};
    for (int i = 0; i < 3; ++i) {
      const auto value = from.number(1);
      if (!value || (i < 2 && !from.eat("-")))
        return std::nullopt;
      part[i] = *value;
    }
    out = theme::oklch(part[0], part[1], part[2]);
  } else if (const auto code = vtr::charconv::hex_to_integer<std::uint32_t>(text);
             code && text.size() == 6) {
    out = given_color(*code);
  }
  // One text for a color, so that a link that was read is written as it was.
  return out && out->widest != theme::gamut::none && as_address(*out).view() == text ? out
                                                                                     : std::nullopt;
}

theme::bounded_text<48> as_code(const given_color& value) noexcept {
  theme::bounded_text<48> out;
  if (!value.fine)
    return out.add("0x").add(value.value.css().view().substr(1));
  value.exact.write(out.add("theme::oklch("), ", ");
  return out.add(")");
}

} // namespace studio
