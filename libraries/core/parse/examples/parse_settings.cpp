// A thermostat gets its settings as lines, "name: value", from programs that end a line with
// LF or with CR LF, and that forget the end of the last one.
#include <cstdio>
#include <string>
#include <string_view>
#include <vtr/parse/feeder.hpp>
#include <vtr/parse/step.hpp>
#include <vtr/parse/testing/check_parser.hpp>
#include <vtr/parse/word.hpp>

using vtr::parse::any_of;
using vtr::parse::decision;

// guide: parser
class setting_lines {
public:
  static constexpr std::size_t lookahead = 2;

  decision step(vtr::parse::cursor& text, auto& settings) {
    if (!have_name_) {
      if (const auto part = text.until(any_of<':', '\r', '\n'>); !part.empty())
        return name_.add(part) ? decision::next : decision::failed; // longer than 24
      if (text[0] != ':' || name_.empty())
        return decision::failed; // a line without a name
      text.skip(1);
      have_name_ = true;
      return decision::next;
    }
    if (const auto part = text.until(any_of<'\r', '\n'>); !part.empty())
      return value_.add(part) ? decision::next : decision::failed;
    std::size_t line_end = 1;
    if (text[0] == '\r') {
      if (text.has(2))
        line_end = text[1] == '\n' ? 2 : 0;
      else if (!text.ended())
        return decision::need_more; // the LF may still come
    }
    if (line_end == 0)
      return decision::failed; // a CR in the middle of a line
    text.skip(line_end);
    line_ends(settings);
    return decision::next;
  }

  bool finish(auto& settings) {
    if (have_name_)
      line_ends(settings); // the last line came without its end
    return name_.empty();  // or there is half a name
  }

private:
  void line_ends(auto& settings) {
    std::string_view value = value_.view();
    if (value.starts_with(' ')) // the one behind the colon
      value.remove_prefix(1);
    settings.set(name_.view(), value);
    name_.clear();
    value_.clear();
    have_name_ = false;
  }

  vtr::parse::word<24> name_;  // put together here: a cut may go through it
  vtr::parse::word<25> value_; // 24, and the space before it
  bool have_name_ = false;
};
// guide: end

struct thermostat {
  static void set(std::string_view name, std::string_view value) {
    std::printf("%-6.*s = %.*s\n", static_cast<int>(name.size()), name.data(),
                static_cast<int>(value.size()), value.data());
  }
};

int main() {
  thermostat kitchen;
  vtr::parse::feeder<setting_lines> lines;
  for (std::string_view arrived : {"target: 21.5\r\nni", "ght: 17\nwindow: op", "en\r"}) {
    std::span<const char> piece = arrived;
    if (lines.feed(piece, kitchen) == vtr::parse::status::failed)
      return 1;
  }
  if (lines.finish(kitchen) != vtr::parse::status::done)
    return 1;

  // guide: check
  struct notes { // writes down what the parser hands out, for the comparison
    std::string& said;
    void set(std::string_view name, std::string_view value) {
      said.append(name).append("=").append(value).append("\n");
    }
  };
  const auto wrong = vtr::parse::testing::check_parser<setting_lines>(
      "target: 21.5\r\nnight: 17\nwindow: open", [](std::string& said) { return notes{said}; });
  // guide: end
  std::puts(wrong ? "depends on the cuts" : "the same however it is cut");
}
