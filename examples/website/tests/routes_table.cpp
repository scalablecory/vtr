// The table that the compiler made of hello-web's routes, a line for each route: the length that a
// request's path is told by, or "else", then the characters that are looked at, counted from 0,
// then the text that is compared, then the method, then the fewest characters of a path whose text
// is looked at, or 0 where the length has told it. routes_test.py compares it with the first page,
// whose picture comes from the text of hello.cpp.
#include "../../hello-web/hello.cpp" // NOLINT(bugprone-suspicious-include): the application

#include <cstdio>
#include <string>
#include <vtr/web/testing/table_steps.hpp>

int main() {
  for (const auto& route : vtr::web::testing::steps_of_routes<api>()) {
    const std::size_t length = route.sections.front().length;
    std::string looked_at, text;
    for (const auto& section : route.sections) {
      for (const std::size_t at : section.looked_at)
        looked_at += (looked_at.empty() ? "" : " ") + std::to_string(at);
      text += section.text;
      if (!section.capture.empty())
        text += "{" + std::string(section.capture) + "}";
    }
    std::printf("%s|%s|%s|%s|%zu\n", length == 0 ? "else" : std::to_string(length).c_str(),
                looked_at.c_str(), text.c_str(), std::string(route.method).c_str(),
                route.sections.front().at_least);
  }
}
