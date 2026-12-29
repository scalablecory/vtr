// Fuzzes the reader of a server's answers: whatever comes, it says the same of it when it comes in
// one piece and when it comes in three, and it uses up no more than there is.
//
// Input: bytes 0 and 1 pick the two cuts, and the answers follow, in which LF stands for CR LF so
// that seeds are plain text. The right answer is a 200 with "hello".
#include "../answers.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace {

struct heard {
  std::vector<load::verdict> verdicts;
  std::string content;
  bool broken = false, in_content = false, ended_by_close = false;
  friend bool operator==(const heard&, const heard&) = default;
};

heard hear(std::string_view all, std::size_t first, std::size_t second) {
  const load::right_answer right{.status = 200, .content = "hello"};
  heard out;
  load::answer_reader reader(right, &out.content);
  std::string left;
  for (const std::string_view piece :
       {all.substr(0, first), all.substr(first, second - first), all.substr(second)}) {
    left += piece;
    // Of exactly this size, so that a read past its end is seen.
    const auto bytes = std::make_unique<char[]>(left.size());
    std::copy(left.begin(), left.end(), bytes.get());
    const std::size_t used = reader.feed({bytes.get(), left.size()},
                                         [&](load::verdict what) { out.verdicts.push_back(what); });
    if (used > left.size())
      __builtin_trap();
    left.erase(0, used);
  }
  out.broken = reader.broken();
  out.in_content = reader.in_content();
  load::verdict last{};
  if (!out.broken && reader.ended_by_close(last)) {
    out.ended_by_close = true;
    out.verdicts.push_back(last);
  }
  return out;
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size < 3 || size > load::answer_reader::head_room / 2)
    return 0;
  std::string all;
  for (std::size_t i = 2; i < size; ++i) {
    if (data[i] == '\n')
      all += '\r';
    all += static_cast<char>(data[i]);
  }
  const std::size_t one = data[0] * all.size() / 255;
  const std::size_t other = data[1] * all.size() / 255;
  const heard whole = hear(all, all.size(), all.size());
  const heard cut = hear(all, std::min(one, other), std::max(one, other));
  if (!(whole == cut))
    __builtin_trap();
  return 0;
}
