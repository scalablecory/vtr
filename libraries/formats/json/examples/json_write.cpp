// Writes JSON: into an array, into a std::string, and a report of any length into a file.
#include <cstdio>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vtr/json/bind.hpp>

namespace json = vtr::json;

// guide: answer
struct reading {
  std::string_view sensor;
  double celsius = 0;
  std::optional<std::string_view> note;
  static constexpr auto json = json::fields("sensor", &reading::sensor, "celsius",
                                            &reading::celsius, "note", &reading::note);
};

void print_answer(const reading& r) {
  char text[80];
  json::writer answer{json::buffer_sink{text}};
  json::write(answer, r);
  if (answer.complete())
    std::printf("%.*s\n", static_cast<int>(answer.out().size()), text);
  else
    std::printf("no answer: %s\n", json::describe(*answer.failure()));
}
// guide: end

// guide: string
struct string_sink {
  std::string* text;
  bool write(std::string_view bytes) noexcept {
    try {
      text->append(bytes);
      return true;
    } catch (...) { // no memory left
      return false;
    }
  }
};

std::optional<std::string> to_text(const reading& r) {
  std::string text;
  json::basic_writer out(string_sink{&text});
  json::write(out, r);
  return out.complete() ? std::optional(std::move(text)) : std::nullopt;
}
// guide: end

// guide: report
struct file_sink {
  std::FILE* file;
  bool write(std::string_view bytes) noexcept {
    return std::fwrite(bytes.data(), 1, bytes.size(), file) == bytes.size();
  }
};

bool write_report(std::FILE* file, int days) {
  json::basic_writer report(file_sink{file});
  report.begin_object();
  report.key("station");
  report.value("roof \"north\"");
  report.key("days");
  report.begin_array();
  for (int day = 1; day <= days; ++day)
    json::write(report, reading{"roof", day * 1.5, {}});
  report.end_array();
  report.end_object();
  return report.complete() && std::fflush(file) == 0;
}
// guide: end

int main() {
  print_answer({"cellar", 11.25, {}});
  print_answer({"cellar", 11.3, "door\topen"});
  print_answer({"cellar", std::numeric_limits<double>::quiet_NaN(), {}});
  print_answer({"cellar", 11.25, "somebody left the door open again, and the light on"});
  if (const auto text =
          to_text({"attic", 30, "windows shut since the third of the month, and no wind"}))
    std::puts(text->c_str());
  if (!write_report(stdout, 3))
    return 1;
  std::puts("");
}
