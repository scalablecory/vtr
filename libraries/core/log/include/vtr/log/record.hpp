// Log records (decision 0108 item 20): what a call site leaves in the ring and a sink
// reads. A record is fixed-size: a monotonic instant, the site it came from (level,
// category and message template, all static), up to `max_fields` typed field values and
// `text_capacity` bytes for the texts the fields copy. Nothing is formatted at the call
// site: a text sink substitutes the fields into the template (vtr/log/text.hpp), a
// structured sink reads each field's name, type and value.
//
// Lifetime: a record holds no pointer into the caller's frame. Its site is a static
// object, its texts are copies; a sink may keep a copy of a record for as long as it likes.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vtr/io/address.hpp>
#include <vtr/time/time.hpp>

namespace vtr::log {

// The severity of a record, lowest first; `config::min_level` drops everything below it at
// compile time.
enum class level : std::uint8_t { debug, info, notice, warning, error };

// The level's one-letter tag (D, I, N, W, E), as the console prints it.
constexpr char level_letter(level lvl) noexcept {
  constexpr char letters[] = {'D', 'I', 'N', 'W', 'E'};
  return letters[static_cast<std::uint8_t>(lvl) % 5];
}

// A subsystem's name for its records. Structural, so it is a template argument: the
// category of a call site is known at compile time, which is what lets a configuration
// compile it out. `color` indexes the 16-colour palette the console (SGR 30-37 and 90-97)
// and the display share: 0 black, 1 red, 2 green, 3 yellow, 4 blue, 5 magenta, 6 cyan,
// 7 white, then the bright forms of the same at 8 to 15.
struct category {
  std::uint16_t id = 0;
  char name[8] = {}; // NUL-padded; at most 7 characters
  std::uint8_t color = 7;

  [[nodiscard]] constexpr std::string_view text() const noexcept {
    std::size_t n = 0;
    while (n < sizeof(name) && name[n] != 0)
      ++n;
    return {name, n};
  }
};

// The categories the libraries' events use. An application's own take ids from
// `app_first` up, so they never collide with these.
namespace cat {
inline constexpr category log{0, "log", 8};
inline constexpr category app{1, "app", 15};
inline constexpr category dhcp{2, "dhcp", 2};
inline constexpr category dns{3, "dns", 6};
inline constexpr category ntp{4, "ntp", 12};
inline constexpr category http{5, "http", 7};
inline constexpr category tls{6, "tls", 5};
inline constexpr category mdns{7, "mdns", 14};
inline constexpr category net{8, "net", 3};
inline constexpr std::uint16_t app_first = 64;
} // namespace cat

inline constexpr std::size_t max_fields = 6;
inline constexpr std::size_t text_capacity = 64;

// What a field holds. `none` only past the record's field count.
enum class field_type : std::uint8_t {
  none,
  signed_int,   // std::int64_t
  unsigned_int, // std::uint64_t
  real,         // double
  boolean,
  duration, // time::duration (nanoseconds)
  ipv4,
  ipv6,
  text, // bytes copied into the record's text area
};

// Where a field's text lies in the record's text area. Trivial, as a union member.
struct text_span {
  std::uint8_t offset;
  std::uint8_t length;
  bool truncated; // the caller's text was longer than the room left for it
};

// One field's value; `field_type` says which member is live.
union field_value {
  std::int64_t sint;
  std::uint64_t uint;
  double real;
  bool boolean;
  std::int64_t ns; // duration
  std::uint32_t v4;
  std::array<std::uint8_t, 16> v6;
  text_span text;
};

// A placeholder's name, as offsets into the site's template text.
struct name_span {
  std::uint16_t offset = 0;
  std::uint8_t length = 0;
};

// A call site: its level, category and message template, parsed at compile time
// (vtr/log/message.hpp makes one static `site` per distinct call). Records point at it.
struct site {
  level lvl = level::info;
  const category* cat = nullptr;
  std::string_view text;
  std::uint8_t field_count = 0;
  std::array<name_span, max_fields> names{};

  [[nodiscard]] constexpr std::string_view name(std::size_t index) const noexcept {
    return text.substr(names[index].offset, names[index].length);
  }
};

// One field as a sink reads it.
struct field_view {
  std::string_view name;
  field_type type = field_type::none;
  field_value value{};
  std::string_view text; // the copied text when type is `text`, else empty
  bool truncated = false;
};

// One log event. 192 bytes: the ring holds `ring_records` of them per core.
struct record {
  time::instant at;               // the producer's clock, read when the call was made
  const site* where = nullptr;    // the call site; never null in a record a sink sees
  field_value values[max_fields]; // the first `where->field_count` are live
  std::uint32_t drops = 0; // its core's ring's drop total when committed (low 32 bits; ring.hpp)
  field_type types[max_fields] = {};
  std::uint8_t core = 0;      // the core that made the record
  std::uint8_t text_used = 0; // bytes of `texts` in use
  char texts[text_capacity];  // the text fields' bytes, one after another

  [[nodiscard]] level lvl() const noexcept { return where->lvl; }
  [[nodiscard]] const category& cat() const noexcept { return *where->cat; }
  [[nodiscard]] std::string_view message() const noexcept { return where->text; }
  [[nodiscard]] std::size_t field_count() const noexcept { return where->field_count; }
  // Field `index` (below field_count()).
  [[nodiscard]] field_view field(std::size_t index) const noexcept {
    field_view f{where->name(index), types[index], values[index], {}, false};
    if (types[index] == field_type::text) {
      const text_span s = values[index].text;
      f.text = std::string_view(texts + s.offset, s.length);
      f.truncated = s.truncated;
    }
    return f;
  }
};

static_assert(sizeof(record) == 192, "decision 0108 item 20: a record is 192 bytes");

} // namespace vtr::log
