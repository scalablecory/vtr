// `json_bind_fuzz`'s checks: one text read into structs in every way there is, which must
// agree with each other. In a header of its own so that `json_fuzz_check_test` can run them
// on texts whose answer is known.
#pragma once

#include <cstddef>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/json/json.hpp>

namespace vtr::json::fuzz {

// A store of pieces, each of exactly the bytes asked for, so that ASan sees a write past one.
struct pieces {
  void* allocate(std::size_t bytes, std::size_t align) noexcept {
    (void)align; // operator new's suffices for what is read here
    asked += bytes;
    all.push_back(std::make_unique<std::byte[]>(bytes == 0 ? 1 : bytes));
    return all.back().get();
  }
  std::vector<std::unique_ptr<std::byte[]>> all;
  std::size_t asked = 0;
};

enum class kind { plain, accented, none };
constexpr auto json_names(kind) {
  return json::names("plain", kind::plain, "\u00e9\"", kind::accented, "", kind::none);
}

// One JSON, as a struct that owns what it holds and as one that looks at the text.
struct kept_part {
  std::string name;
  std::vector<int> counts = {1, 2};
  std::optional<double> ratio;
  std::optional<fuzz::kind> kind;
  static constexpr auto json =
      json::members(json::at_most(6, json::or_default(&kept_part::counts)));
};
struct kept {
  std::vector<kept_part> parts;
  std::string note = "none";
  std::map<std::string, float> weights;
  std::vector<bool> flags;
  static constexpr auto json = json::members(
      json::or_default(&kept::note, &kept::weights, &kept::flags), json::refuse_unknown);
};
inline constexpr int two[] = {1, 2};
struct seen_part {
  std::string_view name;
  std::span<const int> counts = two;
  std::optional<double> ratio;
  std::optional<fuzz::kind> kind;
  static constexpr auto json =
      json::members(json::at_most(6, json::or_default(&seen_part::counts)));
};
struct seen {
  std::span<const seen_part> parts;
  std::string_view note = "none";
  std::map<std::string, float> weights;
  std::vector<bool> flags;
  static constexpr auto json = json::members(
      json::or_default(&seen::note, &seen::weights, &seen::flags), json::refuse_unknown);
};
// Without a heap at all: what a json::room is for.
struct placed {
  std::span<const seen_part> parts;
  std::string_view note;
  std::span<const bool> flags;
  static constexpr auto json =
      json::members(json::or_default(&placed::note, &placed::flags), json::refuse_unknown);
};

// Whether a text for a person holds nothing but printable bytes and line ends, in UTF-8.
inline bool harmless(std::string_view text) {
  const auto* p = reinterpret_cast<const unsigned char*>(text.data());
  const auto* const end = p + text.size();
  while (p < end) {
    const std::size_t n = detail::utf8_sequence_length(p, end);
    if (n == 0 || (*p < 0x20 && *p != '\n') || *p == 0x7f || (*p == 0xc2 && p[1] < 0xa0))
      return false;
    p += n;
  }
  return true;
}

// What is wrong with a refusal, or nullptr.
inline const char* check_mistake(std::string_view text, const mistake& why) {
  if (why.offset > text.size())
    return "an offset past the text";
  if (place_of(text, why.offset) != place{why.line, why.column})
    return "a place that is not the offset's";
  if (!harmless(explain(text, why)))
    return "an explanation that is not printable";
  return nullptr;
}

inline bool same(const mistake& a, const mistake& b) {
  return a.code == b.code && a.offset == b.offset && a.pointer == b.pointer && a.names == b.names;
}

// Reads `text` into a room for texts of `Bytes`, on the heap at its size; what is wrong, or
// nullptr. A longer text says nothing.
template <std::size_t Bytes>
const char* check_room(std::string_view text) {
  if (text.size() > Bytes)
    return nullptr;
  const auto memory = std::make_unique<room<placed, Bytes>>();
  const auto got = read<placed>(text, *memory);
  if (got.has_value())
    return nullptr;
  switch (got.error().code) {
  case error::overflow:
    return "a room that a text of its length fills";
  // What is only said of a member that the struct names, whose pointer always has a place.
  case error::wrong_type:
  case error::missing_member:
  case error::duplicate_member:
  case error::not_integer:
  case error::out_of_range:
  case error::too_long:
  case error::unknown_name:
    return got.error().pointer_lost ? "a pointer without a place" : nullptr;
  default:
    return nullptr;
  }
}

// Reads `text` as a `kept`, and in every other way; what disagrees, or nullptr.
inline const char* check_struct(std::string_view text) {
  for (const char* wrong : {check_room<64>(text), check_room<300>(text)})
    if (wrong != nullptr)
      return wrong;
  const auto owned = read<kept>(text);
  pieces store;
  const auto viewed = read<seen>(text, store);
  if (owned.has_value() != viewed.has_value())
    return "a struct that owns and one that looks differ in what they take";
  // read_at goes down further than read, so what read finds too deep it may take, or refuse for
  // what comes later.
  const bool too_deep = !owned.has_value() && owned.error().code == error::too_deep;
  const auto deep = read_at<kept>(text, "");
  if (deep.has_value() != owned.has_value() && !too_deep)
    return "read_at of the whole text is not read";
  if (!owned.has_value()) {
    if (!same(owned.error(), mistake(text, viewed.error())))
      return "a struct that owns and one that looks are refused differently";
    if (!too_deep && !same(owned.error(), deep.error()))
      return "read_at of the whole text is refused differently";
    return check_mistake(text, owned.error());
  }
  if (store.asked > most_memory<seen>(text.size()))
    return "more memory than most_memory says";
  const std::string line = to_text(*owned);
  if (line != to_text(*viewed) || line != to_text(*deep))
    return "two ways to read have two values";
  for (const std::string& again : {line, to_text(*owned, indented)}) {
    const auto reread = read<kept>(again);
    if (!reread.has_value() || to_text(*reread) != line)
      return "what is written does not read as it was";
  }
  return nullptr;
}

// The same for a list read whole and one element at a time, at the pointer `at`.
inline const char* check_list(std::string_view text, std::string_view at) {
  const auto whole = read_at<std::vector<kept_part>>(text, at);
  std::size_t n = 0;
  for (const auto& next : each<kept_part>(text, at)) {
    if (n > text.size())
      return "a loop that does not end";
    if (!next.has_value()) {
      if (whole.has_value())
        return "each refuses what read_at takes";
      if (!same(next.error(), whole.error()))
        return "each and read_at refuse differently";
      return check_mistake(text, next.error());
    }
    if (whole.has_value() && (n >= whole->size() || to_text((*whole)[n]) != to_text(*next)))
      return "each and read_at have two values";
    ++n;
  }
  if (!whole.has_value())
    return "each takes what read_at refuses";
  return n == whole->size() ? nullptr : "each leaves elements out";
}

} // namespace vtr::json::fuzz
