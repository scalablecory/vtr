// What does not compile, and the text that says so (parse_step_refused_N, CMakeLists.txt).
#include <type_traits>
#include <vtr/parse/feeder.hpp>
#include <vtr/parse/step.hpp>

#if !defined(VTR_CASE)
#define VTR_CASE 0 // compiles
#endif

using answer = std::conditional_t<VTR_CASE == 2, bool, vtr::parse::decision>; // no decision

class parser {
public:
  static constexpr std::size_t lookahead = VTR_CASE == 3 ? 0 : 1;
  answer step(vtr::parse::cursor& text, auto&) {
    text.skip(1);
    return {};
  }
#if VTR_CASE != 1 // may the input end here?
  bool finish(auto&) { return true; }
#endif
};

int main() {
#if VTR_CASE == 4
  vtr::parse::feeder<parser, 2> feeder; // the parser says 1
  (void)feeder;
#endif
  return vtr::parse::run(parser{}, "a", [](char) {}) == vtr::parse::status::done ? 0 : 1;
}
