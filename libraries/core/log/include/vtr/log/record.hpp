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
inline constexpr category boot{9, "boot", 13}; // a host's steps from power-on to serving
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

// What a record of an operation carries besides its id (decision 0244 item 2), in its last
// field slot: the instant the operation started and its parent's id (0: none). Trivial, as
// a union member.
struct operation_link {
  std::int64_t started_ns; // a time::instant's ns
  std::uint32_t parent;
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
  operation_link link; // only in an operation record's last slot (record::link_slot)
};

// A placeholder's name, as offsets into the site's template text.
struct name_span {
  std::uint16_t offset = 0;
  std::uint8_t length = 0;
};

// What a record is (decision 0244 item 1): a one-shot event, or one of an operation's
// records (vtr/log/operation.hpp), or the drain's drop warning. Static, in the site.
enum class kind : std::uint8_t {
  event,     // a one-shot record (logger::info and the others)
  start,     // an operation began; the message is its label
  progress,  // an open operation's state changed; the message is the state
  done,      // the operation ended as it should; the message is its result
  failed,    // the operation ended in a failure; the message says which
  cancelled, // nothing ended the operation before its token went (an exception, a stop)
  drops,     // the drain's warning that a core's ring dropped records (logger.hpp)
};

// Whether records of kind `what` belong to an operation (they carry its id, parent and
// start).
constexpr bool of_operation(kind what) noexcept {
  return what != kind::event && what != kind::drops;
}
// Whether `what` ends an operation.
constexpr bool ends_operation(kind what) noexcept {
  return what == kind::done || what == kind::failed || what == kind::cancelled;
}

// What a wait record says (operation::wait, decision 0244 amendment A4): `until`, a wait
// with a deadline, whose record carries the time left at its instant past the message's
// fields (record::wait_left); `amount`, a wait whose message names what it waits for (the
// bytes queued); `over`, the end of the operation's wait. `none` in every other site.
enum class wait_mark : std::uint8_t { none, until, amount, over };

// A call site: its level, category, kind and message template, parsed at compile time
// (vtr/log/message.hpp makes one static `site` per distinct call). Records point at it.
struct site {
  level lvl = level::info;
  // A status (operation::status, decision 0244 amendment A2): a progress record that states
  // its line's current state, which the line-per-record sinks (the console, text_grid's
  // log sink) leave out; only kind::progress sites have it.
  bool quiet = false;
  // An aside (operation::aside): a progress record that the console and text_grid's log
  // sink leave out, and that the sinks for a reader who asked for every record (the web
  // host's live log, a recording) keep. Only kind::progress sites have it, never with quiet.
  bool aside = false;
  // A wait (operation::wait, waited): an aside, so the console and text_grid's log sink
  // leave it out, which a sink that draws a line per operation shows after the line's
  // state until the wait is over. Only kind::progress sites have it.
  wait_mark wait = wait_mark::none;
  const category* cat = nullptr;
  std::string_view text;
  std::uint8_t field_count = 0;
  log::kind kind = log::kind::event;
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
  std::uint32_t op = 0;    // an operation record's id (never 0); 0 in any other record
  field_type types[max_fields] = {};
  std::uint8_t core = 0;      // the core that made the record
  std::uint8_t text_used = 0; // bytes of `texts` in use
  char texts[text_capacity];  // the text fields' bytes, one after another

  [[nodiscard]] level lvl() const noexcept { return where->lvl; }
  [[nodiscard]] const category& cat() const noexcept { return *where->cat; }
  [[nodiscard]] std::string_view message() const noexcept { return where->text; }
  [[nodiscard]] std::size_t field_count() const noexcept { return where->field_count; }
  [[nodiscard]] log::kind kind() const noexcept { return where->kind; }

  // The field slot an operation record keeps its link in (decision 0244 item 2), past the
  // at most `max_fields - 1` fields its message has.
  static constexpr std::size_t link_slot = max_fields - 1;
  // For a record of an operation (of_operation(kind())): its id, its parent's (0: none),
  // and the instant it started (a start's own instant).
  [[nodiscard]] std::uint32_t op_id() const noexcept { return op; }
  [[nodiscard]] std::uint32_t parent() const noexcept { return values[link_slot].link.parent; }
  [[nodiscard]] time::instant started() const noexcept {
    return time::instant{values[link_slot].link.started_ns};
  }
  // A wait with a deadline (where->wait is wait_mark::until): the time left at `at`, so the
  // deadline is `at` plus it; it may be negative (a deadline already past). Kept past the
  // message's fields.
  [[nodiscard]] time::duration wait_left() const noexcept {
    return time::duration{values[field_count()].ns};
  }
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
