// A thermostat without a heap: takes a plan for the day out of a message, and finds the coldest
// hour of a forecast that is too long to keep.
#include <cstddef>
#include <cstdio>
#include <optional>
#include <span>
#include <string_view>
#include <vtr/arena/arena.hpp>
#include <vtr/json/bind.hpp>
#include <vtr/json/members.hpp>
#include <vtr/json/memory.hpp>

namespace json = vtr::json;

// guide: plan
struct step {
  std::string_view at;
  float celsius = 0;
  static constexpr auto json = json::members();
};

struct plan {
  std::string_view name;
  std::span<const step> steps;
  static constexpr auto json = json::members(json::at_most(24, &plan::steps));
};
static_assert(json::most_memory<plan>(512) <= 1600);

void take(std::string_view message) {
  std::byte room[1700];
  vtr::alloc::arena memory(room);
  const auto wanted = json::read<plan>(message, memory);
  if (!wanted) {
    const std::string_view where = wanted.error().pointer;
    std::printf("refused%.*s: %s\n", static_cast<int>(where.size()), where.data(),
                json::describe(wanted.error()));
    return;
  }
  std::printf("%.*s\n", static_cast<int>(wanted->name.size()), wanted->name.data());
  for (const step& s : wanted->steps)
    std::printf("  %.1f from %.*s\n", static_cast<double>(s.celsius), static_cast<int>(s.at.size()),
                s.at.data());
}
// guide: end

// guide: hours
struct hour {
  json::bounded<char, 5> at;
  float celsius = 0;
  static constexpr auto json = json::members();
};

// Empty: the text is broken or has no hours, and `in` knows which.
std::optional<hour> coldest(json::reader& in) {
  std::optional<hour> found;
  if (!in.find("hours") || in.next() != json::token::begin_array)
    return std::nullopt;
  while (in.more()) {
    std::byte room[64];
    vtr::alloc::arena notes(room);
    const auto next = json::read_next<hour>(in, notes);
    if (!next)
      return std::nullopt;
    if (!found || next->celsius < found->celsius)
      found = *next;
  }
  return found;
}
// guide: end

void print_coldest(std::string_view text) {
  json::reader in(text);
  if (const auto found = coldest(in))
    std::printf("coldest at %.*s: %.1f\n", static_cast<int>(found->at.size()), found->at.data(),
                static_cast<double>(found->celsius));
  else if (in.failure())
    std::printf("byte %d: %s\n", static_cast<int>(in.offset()), json::describe(*in.failure()));
  else
    std::puts("no hours");
}

int main() {
  take(R"({"name": "caf\u00e9", "steps": [{"at": "06:00", "celsius": 21}, )"
       R"({"at": "22:30", "celsius": 16.5}]})");
  take(R"({"name": "attic", "steps": [{"at": "06:00", "celsius": "warm"}]})");

  print_coldest(R"({"place": {"hours": 1}, "hours": [{"at": "09:00", "celsius": -4, "sky": "snow"},
    {"at": "12:00", "celsius": -2.5}, {"at": "15:00", "celsius": -6.5}]})");
  print_coldest(R"({"hours": [{"at": "09:00", "celsius": -4}, {"at": "noon", "celsius": null}]})");
  print_coldest(R"({"hours": [{"at": "09:00", "celsius": -4})");
  print_coldest(R"({"error": "no such place"})");
}
