// Writes a command for the GPSDO HAT, with its checksum:
// hatproto_say BAUD 230400 > /dev/ttyAMA0
#include <array>
#include <cstdio>
#include <string_view>
#include <vector>
#include <vtr/core/output.hpp>
#include <vtr/hatproto/text.hpp>

using namespace vtr;

int main(int count, char** words) {
  if (count < 2) {
    std::fputs("which command? For example: hatproto_say SURVEY START\n", stderr);
    return 2;
  }
  std::array<char, hatproto::max_sentence> line;
  const std::vector<std::string_view> rest(words + 2, words + count);
  const auto length = hatproto::format_command(line, words[1], rest);
  if (!length) {
    std::fputs("a command is a name in capitals and up to 8 words, without , * $ or !\n", stderr);
    return 1;
  }
  std::fwrite(line.data(), 1, *length, stdout);
  return vtr::end_of_output();
}
