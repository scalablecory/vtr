// What a sound card's driver says of the effects of one output, and what an installation changes
// there (decision 0254 items 17 to 19). All of it is about values in memory: nothing here reads
// or writes the registry.
//
// Below the interface of an output there are keys FX\0, FX\1 and so on, one for each kind of
// plug that the driver has effects for. A value names an effect by itself or in a list. Ours is
// put behind the maker's into the list of endpoint effects, and nothing of the maker's is
// changed. Windows was seen to play so (tools/winvm, build 26300; decision 0254, Evidence):
//
//   an endpoint effect named by itself hides the whole list, ours with it;
//   one named in the way of Windows Vista falls silent when there is a list, and says nothing
//   where the driver has a stream or a mode effect as well: then that one plays, also beside
//   ours;
//   a mode effect named by itself, or in a list, is heard beside ours.
//
// The first is refused, and the second where nothing but it plays.
#pragma once
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace vtr::audio_effect::windows {
// A value as the registry has it.
struct reg_value {
  std::uint32_t type = 0;
  std::vector<std::byte> bytes;
  bool operator==(const reg_value&) const = default;
};
[[nodiscard]] reg_value text_value(std::string_view);                    // REG_SZ, of ASCII
[[nodiscard]] reg_value list_value(const std::vector<std::string>& all); // REG_MULTI_SZ
// The texts of a value of either type, without empty ones; nothing if it is of another type or
// holds what no effect's id does.
[[nodiscard]] std::optional<std::vector<std::string>> texts_of(const reg_value&);

// Names of values, and effects' ids, are the same in capitals and without.
[[nodiscard]] bool same_name(std::string_view a, std::string_view b) noexcept;
struct name_order {
  using is_transparent = void;
  bool operator()(std::string_view a, std::string_view b) const noexcept;
};
using reg_values = std::map<std::string, reg_value, name_order>;

// One of the keys FX\0, FX\1...
struct effect_key {
  std::string number; // "0"
  reg_values values;
  std::vector<std::string> keys; // below it
};

// One line of an INF file: a value set to a text, or a list made longer by what it does not
// have yet.
struct edit {
  std::string name;
  bool list = false;
  std::vector<std::string> texts;
  bool operator==(const edit&) const = default;
};

// Whether the key names an effect that is not `ours`, in any way.
[[nodiscard]] bool has_makers_effects(const effect_key&, std::string_view ours);

// What brings the effect `ours`, an id in braces, into a key; nothing if it is in its list
// already. A key without values is one that the driver does not have. Throws: `state_conflict`
// (`install_error::makers_effects`) for a maker's effect that ours would silence, or the other
// way round, and for a value that is not as Microsoft describes it.
[[nodiscard]] std::vector<edit> to_bring(const effect_key&, std::string_view ours);

// What takes it out again, whatever else has come to the key or gone since.
struct undoing {
  std::map<std::string, std::optional<reg_value>, name_order> values; // nothing: it goes
  // Nothing is left but what `to_bring` gives a key that was not there: so the key goes too.
  // The key below it with the name `ours` is not counted, as it goes in any case.
  bool whole_key = false;
};
[[nodiscard]] undoing to_take_out(const effect_key&, std::string_view ours);
} // namespace vtr::audio_effect::windows
