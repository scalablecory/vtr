// Cuts a text at every place, and lets it end at every place, for the parser of mail_text.hpp
// and for one with the usual mistake: it takes a part of a word for a word.
#include "mail_text.hpp"
#include <cstdio>
#include <string_view>
#include <vtr/parse/testing/check_parser.hpp>

// guide: wrong
class word_counter {
public:
  static constexpr std::size_t lookahead = 1;

  decision step(vtr::parse::cursor& text, auto& count) {
    if (text.until(any_of<' '>).empty())
      text.skip(1);
    else
      count(1); // wrong: the word may go on in the next piece
    return decision::next;
  }
  bool finish(auto&) { return true; }
};
// guide: end

template <class Parser>
void check(const char* name, std::string_view text) {
  // guide: call
  const auto wrong = vtr::parse::testing::check_parser<Parser>(text);
  if (!wrong)
    std::printf("%s: the same however it is cut\n", name);
  else if (wrong->cut)
    std::printf("%s: \"%.*s\" is read otherwise when cut at byte %zu\n", name,
                static_cast<int>(wrong->end), text.data(), *wrong->cut);
  // guide: end
  else
    std::printf("%s: \"%.*s\" is read otherwise in single bytes\n", name,
                static_cast<int>(wrong->end), text.data());
}

int main() {
  check<mail_text>("mail_text", "Hi,\r\n\r\n..bashrc.\r\n.\r\n");
  check<word_counter>("word_counter", "cut me");
}
