// What an installation changes in a driver's keys, and how it is taken back; contract in
// effect_keys.hpp.
#include "effect_keys.hpp"

#include <algorithm>
#include <array>
#include <span>
#include <utility>
#include <vtr/audio_effect/install_error.hpp>

namespace vtr::audio_effect::windows {
namespace {
using std::string;
using std::string_view;
using texts = std::vector<string>;
constexpr std::uint32_t text_type = 1, list_type = 7; // REG_SZ, REG_MULTI_SZ

// The places of effects in a key, as Microsoft's audioenginebaseapo.h numbers them.
constexpr string_view kinds = "{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},0", // of plugs
    endpoint = "{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},7",
                      endpoints = "{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},15",
                      endpoint_modes = "{D3993A3F-99C2-4402-B5EC-A92A0367664B},7",
                      any_plug = "{00000000-0000-0000-0000-000000000000}";
constexpr std::array vista{string_view("{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},1"),
                           string_view("{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},2")};
// A stream and a mode effect, by itself and in a list.
constexpr std::array heard_beside{string_view("{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},5"),
                                  string_view("{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},6"),
                                  string_view("{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},13"),
                                  string_view("{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},14")};
// The three ways of playing that an endpoint effect is for if its driver does not say:
// AUDIO_SIGNALPROCESSINGMODE_DEFAULT, _COMMUNICATIONS and _SPEECH.
constexpr std::array usual_modes{"{C18E2F7E-933D-4965-B7D1-1EEF228D2AF3}",
                                 "{98951333-B9CD-48B1-A0A3-FF40682D73F7}",
                                 "{FC1CFC9B-B9D6-4CFA-B5E0-4BB2166878B2}"};

constexpr char small_letter(char c) {
  return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}
bool has(const texts& in, string_view one) {
  return std::ranges::any_of(in, [&](const string& each) { return same_name(each, one); });
}

void add_units(string_view text, std::vector<std::byte>& to) { // with a zero at its end
  for (const char c : text) {
    to.push_back(static_cast<std::byte>(c));
    to.push_back(std::byte{});
  }
  to.insert(to.end(), 2, std::byte{});
}

// The texts of the value `name`: none if there is no such value.
texts named(const effect_key& in, string_view name) {
  const auto at = in.values.find(name);
  if (at == in.values.end())
    return {};
  auto found = texts_of(at->second);
  if (!found)
    raise<state_conflict>(install_error::makers_effects);
  return std::move(*found);
}
bool any_in(const effect_key& in, std::span<const string_view> names) {
  return std::ranges::any_of(names, [&](string_view name) { return !named(in, name).empty(); });
}
} // namespace

bool same_name(string_view a, string_view b) noexcept {
  return std::ranges::equal(a, b, {}, small_letter, small_letter);
}
bool name_order::operator()(string_view a, string_view b) const noexcept {
  return std::ranges::lexicographical_compare(a, b, {}, small_letter, small_letter);
}

reg_value text_value(string_view text) {
  reg_value made{.type = text_type, .bytes = {}};
  add_units(text, made.bytes);
  return made;
}

reg_value list_value(const texts& all) {
  reg_value made{.type = list_type, .bytes = {}};
  for (const string& each : all)
    add_units(each, made.bytes);
  made.bytes.insert(made.bytes.end(), 2, std::byte{});
  return made;
}

std::optional<texts> texts_of(const reg_value& of) {
  if ((of.type != text_type && of.type != list_type) || of.bytes.size() % 2 != 0)
    return std::nullopt;
  texts made;
  string one;
  // The last zero may be missing: who writes a value need not give it.
  for (std::size_t i = 0; i < of.bytes.size(); i += 2) {
    const auto low = std::to_integer<unsigned char>(of.bytes[i]);
    if (of.bytes[i + 1] != std::byte{} || low >= 0x80)
      return std::nullopt;
    if (low != 0)
      one += static_cast<char>(low);
    else if (!one.empty())
      made.push_back(std::exchange(one, {}));
  }
  if (!one.empty())
    made.push_back(std::move(one));
  return made;
}

bool has_makers_effects(const effect_key& in, string_view ours) {
  const texts list = named(in, endpoints);
  return any_in(in, vista) || any_in(in, heard_beside) || !named(in, endpoint).empty() ||
         std::ranges::any_of(list, [&](const string& each) { return !same_name(each, ours); });
}

std::vector<edit> to_bring(const effect_key& in, string_view ours) {
  const texts list = named(in, endpoints);
  // Beside a list or one of the later ways, Windows does not play what is named in the ways of
  // Vista: then it was silent before ours came.
  if (!named(in, endpoint).empty() ||
      (list.empty() && any_in(in, vista) && !any_in(in, heard_beside)))
    raise<state_conflict>(install_error::makers_effects);
  if (has(list, ours))
    return {};
  std::vector<edit> made;
  if (in.values.empty())
    made.push_back({.name = string(kinds), .texts = {string(any_plug)}});
  made.push_back({.name = string(endpoints), .list = true, .texts = {string(ours)}});
  if (!in.values.contains(endpoint_modes))
    made.push_back({.name = string(endpoint_modes),
                    .list = true,
                    .texts = {usual_modes.begin(), usual_modes.end()}});
  return made;
}

undoing to_take_out(const effect_key& in, string_view ours) {
  undoing made;
  const auto at = in.values.find(endpoints);
  auto list = at == in.values.end() ? std::nullopt : texts_of(at->second);
  if (list && std::erase_if(*list, [&](const string& one) { return same_name(one, ours); }) != 0) {
    made.values[at->first] = list->empty() ? std::nullopt : std::optional(list_value(*list));
    if (list->empty())
      // It was made for ours, if it is as we make it: there is no endpoint effect to need it.
      if (const auto modes = in.values.find(endpoint_modes);
          modes != in.values.end() &&
          modes->second == list_value({usual_modes.begin(), usual_modes.end()}))
        made.values[modes->first] = std::nullopt;
  }
  const bool ours_was_there =
      !made.values.empty() ||
      std::ranges::any_of(in.keys, [&](const string& key) { return same_name(key, ours); });
  const auto left = [&](const auto& value) {
    const auto gone = made.values.find(value.first);
    return gone == made.values.end() || gone->second.has_value();
  };
  made.whole_key =
      ours_was_there &&
      std::ranges::none_of(in.values,
                           [&](const auto& value) {
                             return left(value) && !(same_name(value.first, kinds) &&
                                                     value.second == text_value(any_plug));
                           }) &&
      std::ranges::all_of(in.keys, [&](const string& key) { return same_name(key, ours); });
  return made;
}
} // namespace vtr::audio_effect::windows
