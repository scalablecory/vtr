// Sends a command to the GPSDO HAT over its serial line, and reads one as the board does.
#include <array>
#include <cstdio>
#include <string_view>
#include <vtr/hatproto/text.hpp>

namespace hatproto = vtr::hatproto;

int main() {
  // guide: command
  std::array<char, hatproto::max_sentence> line;
  const std::array<std::string_view, 1> speed{"230400"};
  const auto length = hatproto::format_command(line, "BAUD", speed);
  if (!length)
    return 1; // a character that a line cannot hold, or too many of them
  std::fwrite(line.data(), 1, *length, stdout); // to the serial port

  for (const std::string_view typed :
       {std::string_view(line.data(), *length), std::string_view("$PVTRC,BAUD,230401*54\r\n")}) {
    if (const auto command = hatproto::parse_command(typed))
      std::printf("%.*s with %.*s\n", int(command->name.size()), command->name.data(),
                  int(command->args[0].size()), command->args[0].data());
    else
      std::puts(command.error() == hatproto::error::bad_checksum ? "damaged on the way"
                                                                 : "refused");
  }
  // guide: end
}
