// Writes JSON without a heap: an answer into an array, and a report of any length into a file.
#include <cstdio>
#include <limits>
#include <optional>
#include <string_view>
#include <vtr/json/bind.hpp>
#include <vtr/json/members.hpp>

namespace json = vtr::json;

// guide: answer
struct reading {
  std::string_view sensor;
  double celsius = 0;
  std::optional<std::string_view> note;
  static constexpr auto json = json::members();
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
  if (!write_report(stdout, 3))
    return 1;
  std::puts("");
}
