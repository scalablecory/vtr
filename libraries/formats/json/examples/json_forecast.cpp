// Takes from a weather service's answer what the program needs, and leaves the rest.
#include <cstdio>
#include <expected>
#include <optional>
#include <string_view>
#include <vtr/arena/arena.hpp>
#include <vtr/json/bind.hpp>

namespace json = vtr::json;

constexpr std::string_view answer = R"({
  "place": {"name": "Troms\u00f8", "height": 10, "tags": ["coast", "north"]},
  "now": {"sky": "snow", "wind": {"speed": 7.2, "from": "NW"}, "temperature": -3.5},
  "hours": [
    {"at": "09:00", "temperature": -4.0, "sky": "snow"},
    {"at": "12:00", "temperature": -2.5, "sky": "clouds"},
    {"at": "15:00", "temperature": -6.5, "sky": "clear"}
  ]
})";

// guide: find
// Goes to the value of the member `name` of the object that is next. false: there is none.
bool find(json::reader& in, std::string_view name) {
  if (in.next() != json::token::begin_object)
    return false;
  while (in.next() == json::token::key) {
    if (json::raw_equals(in.text(), name))
      return true;
    in.skip();
  }
  return false;
}

// The temperature now. Empty: there is none, or the text is broken before its end.
std::optional<double> temperature_now(std::string_view text) {
  json::reader in(text);
  if (!find(in, "now") || !find(in, "temperature") || in.next() != json::token::number)
    return std::nullopt;
  const auto degrees = json::to_double(in.text());
  if (!degrees || in.next() == json::token::error) // half an answer: -3 of -3.5
    return std::nullopt;
  return *degrees;
}
// guide: end

// guide: hours
struct hour {
  json::bounded<char, 5> at;
  double temperature = 0;
  static constexpr auto json = json::fields("at", &hour::at, "temperature", &hour::temperature);
};

struct fault {
  json::error code;
  std::size_t offset; // in the whole text
};

// The coldest hour of the forecast. `missing_member`: it has no list "hours", or an empty one.
std::expected<hour, fault> coldest(std::string_view text) {
  json::reader in(text);
  if (!find(in, "hours") || in.next() != json::token::begin_array)
    return std::unexpected(fault{in.failure().value_or(json::error::missing_member), in.offset()});
  std::optional<hour> found;
  while (in.next() != json::token::end_array) {
    const std::size_t start = in.offset();
    const json::token last = in.skip();
    if (last == json::token::error)
      return std::unexpected(fault{*in.failure(), in.offset()});
    if (last != json::token::end_object) // a text or a number in the list
      return std::unexpected(fault{json::error::wrong_type, start});
    const std::string_view element = text.substr(start, in.offset() + in.text().size() - start);
    std::byte room[256];
    vtr::alloc::arena notes(room);
    const auto next = json::read<hour>(element, notes);
    if (!next)
      return std::unexpected(fault{next.error().code, start + next.error().offset});
    if (!found || next->temperature < found->temperature)
      found = *next;
  }
  if (!found)
    return std::unexpected(fault{json::error::missing_member, in.offset()});
  return *found;
}
// guide: end

void print_coldest(std::string_view text) {
  const auto found = coldest(text);
  if (found)
    std::printf("coldest at %.*s: %.1f degrees\n", static_cast<int>(found->at.size()),
                found->at.data(), found->temperature);
  else
    std::printf("no forecast, byte %d: %s\n", static_cast<int>(found.error().offset),
                json::describe(found.error().code));
}

int main() {
  if (const auto degrees = temperature_now(answer))
    std::printf("now %.1f degrees\n", *degrees);
  if (!temperature_now(answer.substr(0, answer.find("-3.5") + 2)))
    std::puts("cut off after -3: no temperature");
  print_coldest(answer);
  print_coldest(R"({"hours": [{"at": "09:00", "temperature": "cold"}]})");
  print_coldest(R"({"hours": ["09:00", "12:00"]})");
  print_coldest(R"({"error": "no such place"})");
  print_coldest(answer.substr(0, answer.size() - 20));
}
