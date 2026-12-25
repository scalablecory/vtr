// What does not compile, and the text that says so (parse_step_refused_N, CMakeLists.txt).
#include <vtr/parse/feeder.hpp>
#include <vtr/parse/step.hpp>

using vtr::parse::cursor;
using vtr::parse::decision;

class parser {
public:
  static constexpr std::size_t lookahead = VTR_CASE == 3 ? 0 : 1;
#if VTR_CASE == 2
  bool step(cursor& text, auto&){// no decision
#else
  decision step(cursor& text, auto&) {
#endif
                                 text.skip(1);
  return {};
}
#if VTR_CASE != 1 // may the input end here?
  bool finish(auto&) {
  return true;
}
#endif
}
;

int main() {
#if VTR_CASE == 4
  vtr::parse::feeder<parser, 2> feeder; // the parser says 1
  (void)feeder;
#endif
  return vtr::parse::run(parser{}, "a", [](char) {}) == vtr::parse::status::done ? 0 : 1;
}
