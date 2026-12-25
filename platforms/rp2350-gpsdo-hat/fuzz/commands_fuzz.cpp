// The Pi's bytes into command_lines and the command parser: every line that comes out was in
// the input, from one '$' to the end of its line, and the same lines come out however the
// bytes are cut into pieces.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <vtr/gpsdo_hat/commands.hpp>

namespace {

std::vector<std::string> lines(std::span<const std::uint8_t> bytes, std::size_t piece) {
  std::vector<std::string> found;
  vtr::gpsdo_hat::command_lines reader;
  while (!bytes.empty()) {
    const auto now = bytes.first(piece < bytes.size() ? piece : bytes.size());
    const std::vector<std::uint8_t> exact(now.begin(), now.end()); // so ASan sees its end
    reader.feed(exact, [&](std::string_view line) { found.emplace_back(line); });
    bytes = bytes.subspan(now.size());
  }
  return found;
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  const std::span<const std::uint8_t> bytes(data, size);
  const std::string all(bytes.begin(), bytes.end());
  const auto whole = lines(bytes, size + 1);
  if (whole != lines(bytes, 1) || whole != lines(bytes, 7))
    __builtin_trap();
  std::size_t from = 0;
  for (const std::string& line : whole) {
    if (line.empty() || line.size() > vtr::hatproto::max_sentence - 2 ||
        line.find('$', 1) != std::string::npos)
      __builtin_trap();
    // The nearest place where it stands whole, with the end of a line after it.
    const std::size_t at = std::min(all.find(line + '\r', from), all.find(line + '\n', from));
    if (at == std::string::npos)
      __builtin_trap();
    from = at + line.size();
    if (const auto c = vtr::hatproto::parse_command(line))
      (void)vtr::gpsdo_hat::is_answer(*c);
  }
  return 0;
}
