// Takes from a weather service's answer what the program needs, and leaves the rest.
#include <print>
#include <string>
#include <string_view>
#include <vtr/json/json.hpp>

namespace json = vtr::json;

constexpr std::string_view answer = R"({
  "place": {"name": "Troms\u00f8", "height": 10, "tags": ["coast", "north"]},
  "now": {"sky": "snow", "wind": {"speed": 7.2, "from": "NW"}, "temperature": -3.5},
  "hours": [
    {"at": "09:00", "temperature": -4.0, "sky": "snow"},
    {"at": "12:00", "temperature": 2.5, "sky": "clouds"},
    {"at": "15:00", "temperature": -6.5, "sky": "clear"}
  ]
})";

// guide: now
void print_now(std::string_view text) {
  if (const auto degrees = json::read_at<double>(text, "/now/temperature"))
    std::println("now {} degrees", *degrees);
  else
    std::println("answer:{}", json::explain(text, degrees.error()));
}
// guide: end

// guide: hours
struct hour {
  std::string at;
  double temperature = 0;
  static constexpr auto json = json::members();
};

void print_frost(std::string_view text) {
  for (const auto& next : json::each<hour>(text, "/hours")) {
    if (!next)
      std::println("answer:{}", json::explain(text, next.error()));
    else if (next->temperature < 0)
      std::println("{} degrees at {}", next->temperature, next->at);
  }
}
// guide: end

int main() {
  print_now(answer);
  print_now(R"({"error": "no such place"})");
  print_now(answer.substr(0, answer.find("-3.5") + 2));

  print_frost(answer);
  print_frost(R"({"hours": [{"at": "09:00", "temperature": -1}, "12:00"]})");
  print_frost(answer.substr(0, answer.size() - 8));
}
