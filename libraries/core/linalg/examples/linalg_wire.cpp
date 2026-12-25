// The kitchen scale again, but its weighings come over a wire, in pieces: a line for each,
// "84213 0", what the sensor says and the grams on it. `parse` knows lines, `charconv` knows
// numbers and `linalg` the straight line through them. None knows of the others.
#include <array>
#include <cstddef>
#include <cstdio>
#include <optional>
#include <span>
#include <string_view>
#include <vtr/charconv/floating.hpp>
#include <vtr/charconv/text.hpp>
#include <vtr/linalg/fit.hpp>
#include <vtr/parse/feeder.hpp>
#include <vtr/parse/word.hpp>

namespace cc = vtr::charconv;
using vtr::parse::decision;

// guide: weighings
class weighings { // hands each line on as weighing(reading, grams)
public:
  static constexpr std::size_t lookahead = 1;

  decision step(vtr::parse::cursor& text, auto& weighing) {
    if (const auto part = text.until(vtr::parse::any_of<' ', '\n'>); !part.empty())
      return word_.add(part) ? decision::next : decision::failed; // no number is so long
    const bool line_ends = text[0] == '\n';
    text.skip(1);
    return word_ends(line_ends, weighing) ? decision::next : decision::failed;
  }
  // The wire closed. The last line may come without its line end; half a line may not.
  bool finish(auto& weighing) {
    return (word_.empty() && !have_reading_) || word_ends(true, weighing);
  }

private:
  bool word_ends(bool line_ends, auto& weighing) {
    const auto number = cc::to_double(word_);
    word_.clear();
    if (!number || line_ends != have_reading_)
      return false;
    if (line_ends)
      weighing(reading_, *number);
    reading_ = *number;
    have_reading_ = !line_ends;
    return true;
  }

  vtr::parse::word<24> word_; // a number, put together here when a piece ends in it
  double reading_ = 0;
  bool have_reading_ = false;
};
// guide: end

// Stands for the wire.
struct serial_port {
  std::array<std::string_view, 4> pieces{"84213 0\n955", "41 100\n107094 2", "00\n129870 400\n",
                                         "175790 800"};
  std::size_t next = 0;
  std::optional<std::span<const char>> read() {
    if (next == pieces.size())
      return std::nullopt;
    return pieces[next++];
  }
};

int complain(const char* why) {
  std::puts(why);
  return 1;
}

int main() {
  serial_port serial;
  // guide: together
  vtr::linalg::line_fitter points({.typical_miss_below = 2}); // a few numbers, not the points
  const auto add = [&](double reading, double grams) { points.add(reading, grams); };
  vtr::parse::feeder<weighings> wire;
  while (auto piece = serial.read())
    if (wire.feed(*piece, add) == vtr::parse::status::failed)
      return complain("no weighing");
  if (wire.finish(add) != vtr::parse::status::done)
    return complain("the wire closed in the middle of a line");
  if (const auto scale = points.fit())
    std::printf("an apple: %s g\n", cc::fixed((*scale)(104310), 1).c_str());
  // guide: end
}
